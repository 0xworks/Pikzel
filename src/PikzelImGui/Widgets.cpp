#include "PikzelImGui/Widgets.h"
#include "Pikzel/Renderer/Color.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

// For GetHoveredID and GetActiveID, which tell EditableHeading whether its text field is in
// use before it is drawn (see there).
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <optional>

namespace Pikzel {

namespace {

constexpr float s_DegreesPerRadian = 180.0f / std::numbers::pi_v<float>;

// The tooltip for the next row (see SetNextRowTooltip). Held here, as ImGui holds the next
// item's width: the UI is drawn on one thread, and a row takes it as soon as it is begun.
std::string s_NextRowTooltip;
// Likewise, the tooltip of its mark (see SetNextRowMark). Empty for no mark.
std::string s_NextRowMark;


// Starts a property row: the label in the first column, then moves to the second column and
// makes the next widget fill it. The row's widgets get IDs scoped by the label, so two
// properties with different labels never clash, and the widgets themselves can be unlabelled.
void
BeginRow(const char* label) {
   ImGui::TableNextRow();
   ImGui::TableSetColumnIndex(0);
   ImGui::AlignTextToFramePadding();
   // The mark goes first, where a narrow column does not cut it off, and is one item with the label,
   // so that the tooltip is shown over both.
   const bool isMarked = !s_NextRowMark.empty();
   if (isMarked) {
      ImGui::BeginGroup();
      const ScopedColor color(ImGuiCol_Text, Theme::BrandIndigoLight);
      ImGui::TextUnformatted(PKZL_ICON_NOT_EQUALS);
      ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
   }
   {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted(label);
   }
   if (isMarked) {
      ImGui::EndGroup();
      s_NextRowTooltip += (s_NextRowTooltip.empty() ? "" : "\n\n") + s_NextRowMark;
      s_NextRowMark.clear();
   }
   // Before the value's width is set: showing a tooltip begins a window, which clears it.
   if (!s_NextRowTooltip.empty()) {
      Widgets::ItemTooltip(s_NextRowTooltip);
      s_NextRowTooltip.clear();
   }
   ImGui::TableSetColumnIndex(1);
   ImGui::SetNextItemWidth(-FLT_MIN);
}


// FloatSettings gives a logarithmic drag's speed as a fraction of the range per pixel, but ImGui
// divides the speed by the range itself before applying it in the logarithmic (0 to 1) space,
// so it expects the speed in the value's units. Without this scaling, a range of 0 to 10^7 moves
// almost nothing per pixel.
float
GetDragSpeed(const Widgets::FloatSettings& settings) {
   return settings.isLogarithmic ? settings.speed * (settings.max - settings.min) : settings.speed;
}


ImGuiSliderFlags
GetSliderFlags(const Widgets::FloatSettings& settings) {
   // Without AlwaysClamp, typing a value in ignores the limits.
   ImGuiSliderFlags flags = settings.min < settings.max ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
   if (settings.isLogarithmic) {
      flags |= ImGuiSliderFlags_Logarithmic;
   }
   return flags;
}


// The result of the number field just drawn, given a value that is not finite, as typing 1e999
// does. No setting means such a value, and files cannot hold one, so the caller keeps the value it
// had: nothing has changed, and there is no finished edit for an undo history to record.
EditResult
GetRejectedResult() {
   EditResult result = Widgets::GetItemResult(false);
   result.isFinished = false;
   return result;
}


// The size of a duotone icon drawn in a square as tall as a frame: a little more than the font
// size. Phosphor draws each icon in the middle seven eighths of its square, so the icon's
// outlines are then about the height of the text's capitals plus its descenders, and leave a
// small margin inside the frame.
float
GetIconSize() {
   return ImGui::GetFontSize() * 1.2f;
}


// Where to draw an icon to centre it in the square at min, as tall as a frame.
ImVec2
GetIconTopLeft(const ImVec2 min) {
   const float inset = 0.5f * (ImGui::GetFrameHeight() - GetIconSize());
   return {min.x + inset, min.y + inset};
}

}


PropertyTable::PropertyTable(const char* id) {
   m_IsOpen = ImGui::BeginTable(id, 2, ImGuiTableFlags_PadOuterX);
   if (m_IsOpen) {
      // The columns share the width in a fixed proportion, so the values of consecutive tables
      // line up with each other, and narrowing the panel squeezes labels and values alike.
      ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 0.35f);
      ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.65f);
   }
}


PropertyTable::~PropertyTable() {
   if (m_IsOpen) {
      ImGui::EndTable();
   }
}


namespace Widgets {

// The border is drawn here, after the field, because ImGui has no color for an active frame's
// border, and turning on FrameBorderSize would put a border on every frame all the time.
EditResult
GetItemResult(const bool isChanged) {
   if (ImGui::IsItemActive()) {
      ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(Theme::EditingOutline), ImGui::GetStyle().FrameRounding, 1_lp);
   }
   return {
      .isChanged = isChanged,
      .isStarted = ImGui::IsItemActivated(),
      .isFinished = ImGui::IsItemDeactivatedAfterEdit(),
   };
}


EditResult
GetInstantResult(const bool isChanged) {
   return {.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
}


EditResult
EditableHeading(const char* id, std::string& text, const char* placeholder) {
   const ScopedId scopedId(id);
   const ScopedFont font(nullptr, Theme::HeadingFontSize);

   // The icon is a button too, so clicking it starts editing the text, as people expect.
   const float iconSize = ImGui::GetFrameHeight();
   const bool isIconClicked = ImGui::InvisibleButton("##Edit", {iconSize, iconSize});
   const bool isIconHovered = ImGui::IsItemHovered();
   const ImVec2 iconMin = ImGui::GetItemRectMin();
   ImGui::SameLine(0.0f, 0.0f);

   // The text reads as a heading: no frame, until the field is hovered or being edited and a
   // frame shows that it is a text field. ImGui only knows that about an item after drawing
   // it, so this asks for the state it had at the end of the previous frame, by the ID the
   // field is about to be drawn with. A frame late is too soon for anyone to notice.
   const ImGuiID textId = ImGui::GetID("##Text");
   const bool isFramed = isIconHovered || ImGui::GetHoveredID() == textId || ImGui::GetActiveID() == textId;
   bool isChanged = false;
   {
      const ScopedColor frame(ImGuiCol_FrameBg, isFramed ? Theme::Background0 : Theme::WithAlpha(Theme::Background0, 0.0f));
      if (isIconClicked) {
         ImGui::SetKeyboardFocusHere();
      }
      ImGui::SetNextItemWidth(-FLT_MIN);
      isChanged = ImGui::InputTextWithHint("##Text", placeholder, &text);
   }
   const EditResult result = GetItemResult(isChanged);

   // Muted until the heading is pointed at, so it does not compete with the name.
   const bool isHighlighted = isIconHovered || ImGui::IsItemHovered() || ImGui::IsItemActive();
   const ImU32 foreground = ImGui::GetColorU32(isHighlighted ? Theme::IconForeground : Theme::TextMuted);
   const ImU32 background = ImGui::GetColorU32(isHighlighted ? Theme::IconBackground : Theme::WithAlpha(Theme::IconBackground, 0.3f));
   DrawIcon(*ImGui::GetWindowDrawList(), GetIconTopLeft(iconMin), GetIconSize(), DuotoneIcons::PencilSimple, foreground, background);
   return result;
}


bool
Section(const char* label, const bool isOpenByDefault) {
   // ImGui draws collapsing headers in its Header colors, which the theme gives to selection.
   // A section is not selected, so it gets a plain background.
   const ScopedColor header(ImGuiCol_Header, Theme::Background3);
   const ScopedColor hovered(ImGuiCol_HeaderHovered, Theme::Background4);
   const ScopedColor active(ImGuiCol_HeaderActive, Theme::Background4);
   return ImGui::CollapsingHeader(label, isOpenByDefault ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
}


void
Text(const char* label, const std::string_view value) {
   const ScopedId id(label);
   BeginRow(label);
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(value.data(), value.data() + value.size());
}


void
Row(const char* label) {
   BeginRow(label);
}


void
ItemTooltip(const std::string_view text) {
   if (text.empty() || !ImGui::BeginItemTooltip()) {
      return;
   }
   ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
   ImGui::TextUnformatted(text.data(), text.data() + text.size());
   ImGui::PopTextWrapPos();
   ImGui::EndTooltip();
}


void
SetNextRowTooltip(const std::string_view tooltip) {
   s_NextRowTooltip = tooltip;
}


void
SetNextRowMark(const std::string_view tooltip) {
   s_NextRowMark = tooltip;
}


EditResult
Float(const char* label, float& value, const FloatSettings& settings) {
   const ScopedId id(label);
   BeginRow(label);
   return FloatValue("##Value", value, settings);
}


EditResult
FloatValue(const char* id, float& value, const FloatSettings& settings) {
   float edited = value;
   const bool isChanged = ImGui::DragFloat(id, &edited, GetDragSpeed(settings), settings.min, settings.max, settings.format, GetSliderFlags(settings));
   if (isChanged) {
      if (!std::isfinite(edited)) {
         return GetRejectedResult();
      }
      value = edited;
   }
   return GetItemResult(isChanged);
}


EditResult
OptionalFloat(const char* label, std::optional<float>& value, const float valueWhenSet, const FloatSettings& settings) {
   const ScopedId id(label);
   BeginRow(label);
   bool isSet = value.has_value();
   EditResult result = GetInstantResult(ImGui::Checkbox("##IsSet", &isSet));
   if (result) {
      value = isSet ? std::optional(valueWhenSet) : std::nullopt;
   }
   if (value) {
      ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
      ImGui::SetNextItemWidth(-FLT_MIN);
      result |= FloatValue("##Value", *value, settings);
   }
   return result;
}


EditResult
Uint32(const char* label, uint32_t& value) {
   const ScopedId id(label);
   BeginRow(label);
   return Uint32Value("##Value", value);
}


EditResult
Uint32Value(const char* id, uint32_t& value) {
   const bool isChanged = ImGui::DragScalar(id, ImGuiDataType_U32, &value, 0.1f);
   return GetItemResult(isChanged);
}


EditResult
Angle(const char* label, float& radians, const float minDegrees, const float maxDegrees) {
   const ScopedId id(label);
   BeginRow(label);
   float degrees = radians * s_DegreesPerRadian;
   const ImGuiSliderFlags flags = minDegrees < maxDegrees ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
   const bool isChanged = ImGui::DragFloat("##Value", &degrees, 0.5f, minDegrees, maxDegrees, "%.1f\xC2\xB0", flags);
   if (isChanged) {
      if (!std::isfinite(degrees)) {
         return GetRejectedResult();
      }
      radians = degrees / s_DegreesPerRadian;
   }
   return GetItemResult(isChanged);
}


EditResult
Vec3(const char* label, std::array<float, 3>& value, const float resetValue, const FloatSettings& settings) {
   const ScopedId id(label);
   BeginRow(label);
   return Vec3Value(value, resetValue, settings);
}


EditResult
Vec3Value(std::array<float, 3>& value, const float resetValue, const FloatSettings& settings) {
   static constexpr const char* axisNames[] = {"X", "Y", "Z"};
   static constexpr ImVec4 axisColors[] = {Theme::AxisX, Theme::AxisY, Theme::AxisZ};
   static constexpr ImVec4 axisHoveredColors[] = {Theme::AxisXHovered, Theme::AxisYHovered, Theme::AxisZHovered};
   static constexpr ImVec4 axisActiveColors[] = {Theme::AxisXActive, Theme::AxisYActive, Theme::AxisZActive};

   // Three equal parts, each a colored axis button joined to a drag field.
   const float width = ImGui::CalcItemWidth();
   const float buttonWidth = ImGui::GetFrameHeight();
   const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
   const float fieldWidth = (width - 3.0f * buttonWidth - 2.0f * spacing) / 3.0f;

   EditResult result;
   for (int axis = 0; axis < 3; ++axis) {
      const ScopedId axisId(axis);
      if (axis > 0) {
         ImGui::SameLine(0.0f, spacing);
      }
      {
         const ScopedColor button(ImGuiCol_Button, axisColors[axis]);
         const ScopedColor hovered(ImGuiCol_ButtonHovered, axisHoveredColors[axis]);
         const ScopedColor active(ImGuiCol_ButtonActive, axisActiveColors[axis]);
         const ScopedStyle rounding(ImGuiStyleVar_FrameRounding, 0.0f);
         if (ImGui::Button(axisNames[axis], {buttonWidth, 0.0f})) {
            value[axis] = resetValue;
            result |= GetInstantResult(true);
         }
      }
      ImGui::SetItemTooltip("Reset to %g", static_cast<double>(resetValue));

      ImGui::SameLine(0.0f, 0.0f);
      ImGui::SetNextItemWidth(fieldWidth);
      result |= FloatValue("##Value", value[axis], settings);
   }
   return result;
}


EditResult
Checkbox(const char* label, bool& value) {
   const ScopedId id(label);
   BeginRow(label);
   return GetInstantResult(ImGui::Checkbox("##Value", &value));
}


EditResult
InputText(const char* label, std::string& value) {
   const ScopedId id(label);
   BeginRow(label);
   return TextValue("##Value", value);
}


EditResult
TextValue(const char* id, std::string& value, const char* hint, const ImGuiInputTextFlags flags) {
   const bool isChanged = hint != nullptr ? ImGui::InputTextWithHint(id, hint, &value, flags) : ImGui::InputText(id, &value, flags);
   return GetItemResult(isChanged);
}


EditResult
Combo(const char* label, int& index, const std::span<const char* const> items) {
   const ScopedId id(label);
   BeginRow(label);
   const bool isChanged = ImGui::Combo("##Value", &index, items.data(), static_cast<int>(items.size()));
   return GetInstantResult(isChanged);
}


EditResult
LinearColor(const char* label, std::array<float, 3>& value, const bool isHdr) {
   const ScopedId id(label);
   BeginRow(label);
   std::array<float, 3> srgb = {LinearToSrgb(value[0]), LinearToSrgb(value[1]), LinearToSrgb(value[2])};
   const bool isChanged = ImGui::ColorEdit3("##Value", srgb.data(), ImGuiColorEditFlags_Float | (isHdr ? ImGuiColorEditFlags_HDR : 0));
   if (isChanged) {
      if (!std::ranges::all_of(srgb, [](const float component) {
             return std::isfinite(component);
          })) {
         return GetRejectedResult();
      }
      value = {SrgbToLinear(srgb[0]), SrgbToLinear(srgb[1]), SrgbToLinear(srgb[2])};
   }
   return GetItemResult(isChanged);
}


void
DrawIcon(ImDrawList& drawList, const ImVec2 topLeft, const float size, const DuotoneIcon& icon, const ImU32 foregroundColor, const ImU32 backgroundColor) {
   ImFont* font = Theme::GetDuotoneIconFont();
   drawList.AddText(font, size, topLeft, backgroundColor, icon.background);
   drawList.AddText(font, size, topLeft, foregroundColor, icon.foreground);
}


void
Icon(const DuotoneIcon& icon) {
   const float squareSize = ImGui::GetFrameHeight();
   const ImVec2 min = ImGui::GetCursorScreenPos();
   ImGui::Dummy({squareSize, squareSize});
   DrawIcon(*ImGui::GetWindowDrawList(), GetIconTopLeft(min), GetIconSize(), icon, ImGui::GetColorU32(Theme::IconForeground), ImGui::GetColorU32(Theme::IconBackground));
}


// Built from an invisible button rather than ImGui::Button, which can only show text: the
// button provides the clicking, hovering and keyboard navigation, and the frame and icon are
// drawn over it. Being an ImGui item, it is disabled by ScopedDisabled like any other, and
// ImGui's disabled alpha fades what is drawn here too.
bool
IconButton(const char* id, const DuotoneIcon& icon, const char* tooltip, const bool isSelected, const IconButtonFill& selectedFill) {
   const float squareSize = ImGui::GetFrameHeight();
   const bool isClicked = ImGui::InvisibleButton(id, {squareSize, squareSize});
   const bool isHovered = ImGui::IsItemHovered();
   const bool isHeld = ImGui::IsItemActive();
   ImGui::SetItemTooltip("%s", tooltip);

   std::optional<ImVec4> fill;
   if (isSelected) {
      fill = isHeld ? selectedFill.activeColor : (isHovered ? selectedFill.hoveredColor : selectedFill.color);
   } else if (isHeld) {
      fill = Theme::Background4;
   } else if (isHovered) {
      fill = Theme::Background3;
   }

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const ImVec2 min = ImGui::GetItemRectMin();
   if (fill) {
      drawList.AddRectFilled(min, ImGui::GetItemRectMax(), ImGui::GetColorU32(*fill), ImGui::GetStyle().FrameRounding);
   }
   // On a selected button's fill, the icon's accent background layer would disappear or clash,
   // so it is drawn faintly in the foreground's color instead, as Phosphor itself draws it.
   const ImVec4 background = isSelected ? Theme::WithAlpha(Theme::IconForeground, 0.3f) : Theme::IconBackground;
   DrawIcon(drawList, GetIconTopLeft(min), GetIconSize(), icon, ImGui::GetColorU32(Theme::IconForeground), ImGui::GetColorU32(background));
   return isClicked;
}

}

}
