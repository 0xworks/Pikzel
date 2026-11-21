#include "PikzelImGui/Widgets.h"
#include "Pikzel/Renderer/Color.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

// For GetHoveredID and GetActiveID, which tell EditableHeading whether its text field is in
// use before it is drawn (see there).
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <cfloat>
#include <numbers>

namespace Pikzel {

namespace {

constexpr float s_DegreesPerRadian = 180.0f / std::numbers::pi_v<float>;


// Starts a property row: the label in the first column, then moves to the second column and
// makes the next widget fill it. The row's widgets get IDs scoped by the label, so two
// properties with different labels never clash, and the widgets themselves can be unlabelled.
void
BeginRow(const char* label) {
   ImGui::TableNextRow();
   ImGui::TableSetColumnIndex(0);
   ImGui::AlignTextToFramePadding();
   {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted(label);
   }
   ImGui::TableSetColumnIndex(1);
   ImGui::SetNextItemWidth(-FLT_MIN);
}


// The EditResult of the widget just drawn.
EditResult
GetItemResult(const bool isChanged) {
   return {
      .isChanged = isChanged,
      .isStarted = ImGui::IsItemActivated(),
      .isFinished = ImGui::IsItemDeactivatedAfterEdit(),
   };
}


// For widgets that change their value in a single click, such as a checkbox: one change is a
// whole edit.
EditResult
GetInstantResult(const bool isChanged) {
   return {.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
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


// A pencil outline, pointing down and to the left, in the square of the given size at min.
// Drawn with lines rather than taken from an icon font: one icon does not justify another font
// dependency. The points are worked out in a unit square (y down) along the pencil's axis,
// from the tip at the bottom left to the end at the top right, then scaled to the square.
void
DrawPencilIcon(ImDrawList* drawList, const ImVec2 min, const float size, const ImU32 color) {
   const ImVec2 axis = {0.7071f, -0.7071f};  // along the pencil, tip to end
   const ImVec2 across = {0.7071f, 0.7071f}; // perpendicular to it
   const ImVec2 tip = {0.2f, 0.8f};
   const ImVec2 end = {0.8f, 0.2f};
   const float halfWidth = 0.12f;
   const float tipLength = 0.22f;
   const float ferruleLength = 0.14f;

   const auto at = [&](const ImVec2 point, const float alongAxis, const float alongAcross) {
      const float x = point.x + axis.x * alongAxis + across.x * alongAcross;
      const float y = point.y + axis.y * alongAxis + across.y * alongAcross;
      return ImVec2(min.x + x * size, min.y + y * size);
   };

   const float thickness = 1.5_lp;
   const ImVec2 outline[] = {
      at(tip, 0.0f, 0.0f),
      at(tip, tipLength, halfWidth),
      at(end, 0.0f, halfWidth),
      at(end, 0.0f, -halfWidth),
      at(tip, tipLength, -halfWidth),
   };
   drawList->AddPolyline(outline, 5, color, thickness, ImDrawFlags_Closed);
   // Where the sharpened tip meets the body, and the band that holds the eraser.
   drawList->AddLine(at(tip, tipLength, halfWidth), at(tip, tipLength, -halfWidth), color, thickness);
   drawList->AddLine(at(end, -ferruleLength, halfWidth), at(end, -ferruleLength, -halfWidth), color, thickness);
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

   const bool isHighlighted = isIconHovered || ImGui::IsItemHovered() || ImGui::IsItemActive();
   DrawPencilIcon(ImGui::GetWindowDrawList(), iconMin, iconSize, ImGui::GetColorU32(isHighlighted ? Theme::Text : Theme::TextMuted));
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


EditResult
Float(const char* label, float& value, const FloatSettings& settings) {
   const ScopedId id(label);
   BeginRow(label);
   const bool isChanged = ImGui::DragFloat("##Value", &value, GetDragSpeed(settings), settings.min, settings.max, settings.format, GetSliderFlags(settings));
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
      const bool isChanged = ImGui::DragFloat("##Value", &*value, GetDragSpeed(settings), settings.min, settings.max, settings.format, GetSliderFlags(settings));
      result |= GetItemResult(isChanged);
   }
   return result;
}


EditResult
Uint32(const char* label, uint32_t& value) {
   const ScopedId id(label);
   BeginRow(label);
   const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_U32, &value, 0.1f);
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
      const bool isChanged = ImGui::DragFloat("##Value", &value[axis], GetDragSpeed(settings), settings.min, settings.max, settings.format, GetSliderFlags(settings));
      result |= GetItemResult(isChanged);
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
   const bool isChanged = ImGui::InputText("##Value", &value);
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
      value = {SrgbToLinear(srgb[0]), SrgbToLinear(srgb[1]), SrgbToLinear(srgb[2])};
   }
   return GetItemResult(isChanged);
}

}

}
