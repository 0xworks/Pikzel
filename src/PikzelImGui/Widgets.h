#pragma once

#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The standard controls for viewing and editing values, used by the editor and by any other
// tool built on PikzelImGui.
//
// Panels build their property editors from these functions rather than from ImGui's widgets
// directly, so every property in the editor is laid out, labelled and behaves the same way:
// a label column on the left, the value filling the column on the right, the same drag speeds
// and reset behaviour, the same axis colors. Styling lives in the Theme; these functions
// decide layout and behaviour.
//
// They are free functions in ImGui's own immediate-mode style: call one each frame to show a
// value, and it reports whether the user changed it. Values are edited in place, through a
// reference.
//
// Property rows only make sense inside a PropertyTable, which sets up the two columns:
//
//    if (const PropertyTable table("Transform"); table) {
//       Widgets::Vec3("Translation", translation);
//       Widgets::Float("Intensity", intensity, {.speed = 10.0f, .min = 0.0f});
//    }
namespace Pikzel {

// What happened to a property this frame.
//
// isChanged is all most code needs, and the result converts to it. The other two describe a
// whole edit, which may span many frames (dragging a value, typing into a field): isStarted is
// set on the frame it began, isFinished on the frame the user let go or confirmed. An undo
// system records one step per edit rather than one per frame from these.
struct EditResult {
   bool isChanged = false;
   bool isStarted = false;
   bool isFinished = false;

   explicit operator bool() const {
      return isChanged;
   }

   EditResult& operator|=(const EditResult& other) {
      isChanged |= other.isChanged;
      isStarted |= other.isStarted;
      isFinished |= other.isFinished;
      return *this;
   }
};

// A two-column table for property rows. Contents are only drawn when it converts to true,
// which it does unless the table is clipped away entirely.
class PropertyTable {
public:
   explicit PropertyTable(const char* id);
   ~PropertyTable();

   PropertyTable(const PropertyTable&) = delete;
   PropertyTable& operator=(const PropertyTable&) = delete;

   explicit operator bool() const {
      return m_IsOpen;
   }

private:
   bool m_IsOpen = false;
};

struct DuotoneIcon;

namespace Widgets {

struct FloatSettings {
   // Change per pixel dragged.
   float speed = 0.01f;
   float min = 0.0f;
   float max = 0.0f; // min == max means no limits
   const char* format = "%.3f";
   // Drag in proportion to the value rather than by a fixed step, for values that span several
   // orders of magnitude, such as luminance. Needs finite limits: speed is then the fraction of
   // the (logarithmic) range moved per pixel. Values near zero are handled by ImGui treating
   // anything below the format's smallest step as zero.
   bool isLogarithmic = false;
};

// A heading whose text can be edited in place, such as an entity's name. Drawn on its own
// line, outside any PropertyTable, in the heading font size and with a pencil icon in front
// to show that it can be edited. When the text is empty, placeholder is shown greyed out.
EditResult EditableHeading(const char* id, std::string& text, const char* placeholder);

// A section of related properties, such as one component, that can be collapsed. Returns
// whether it is open.
bool Section(const char* label, bool isOpenByDefault = true);

// A read-only row.
void Text(const char* label, std::string_view value);

// Starts a row whose value the caller draws, for a control too specific to a panel to be one
// of these: the label, then the next widget filling the value column. Push an ID around the
// row's widgets, as the other rows do with their labels.
void Row(const char* label);

// A tooltip for the last item, shown on hovering over it, wrapped to a readable width rather than
// running across the window as ImGui::SetItemTooltip's does. Blank lines separate paragraphs.
void ItemTooltip(std::string_view text);

// Gives the next row a tooltip, shown on hovering over its label, as ImGui's SetNextItem
// functions do for the next item. Whichever row is begun next takes it, and empty clears it, so
// a caller drawing a field through a widget that begins its own row can still describe it.
// What a property means goes here, in every panel. A tooltip on the value itself is only for more
// about that value, such as the id of the asset it names.
void SetNextRowTooltip(std::string_view tooltip);

// Marks the next row's label with a "not equal" sign, for a value that stands for several that
// differ, as when several entities are edited at once. tooltip says so in full, and is shown after the
// row's own. Empty clears it.
void SetNextRowMark(std::string_view tooltip);

// The EditResult of an ImGui field the caller drew, for one too specific to be one of these.
// Call it straight after the field. A field edited over several frames (a drag, typing) also
// gets a border in Theme::EditingOutline while it is in use, as every field here does, so the
// one value that is changing is easy to find.
EditResult GetItemResult(bool isChanged);
// The same, for a field changed in a single click, such as a checkbox: one change is a whole
// edit, and there is nothing in progress to outline.
EditResult GetInstantResult(bool isChanged);

// Each *Value function draws a field alone, without a row's label, for a row the caller started
// (see Row) or a field outside a PropertyTable, such as in a toolbar or a dialog. It is as wide
// as the next item's width. id is its ImGui label: "##Name" keeps it hidden, and anything
// before the ## is drawn beside the field, as ImGui does.

EditResult Float(const char* label, float& value, const FloatSettings& settings = {});
EditResult FloatValue(const char* id, float& value, const FloatSettings& settings = {});

// An optional value: a checkbox for whether it is set, and the value beside it when it is.
// Setting it starts it at valueWhenSet.
EditResult OptionalFloat(const char* label, std::optional<float>& value, float valueWhenSet, const FloatSettings& settings = {});

EditResult Uint32(const char* label, uint32_t& value);
EditResult Uint32Value(const char* id, uint32_t& value);

// An angle stored in radians and shown in degrees, which people find easier to read.
EditResult Angle(const char* label, float& radians, float minDegrees = 0.0f, float maxDegrees = 0.0f);

// Three values with colored X, Y and Z labels. Clicking a label resets that component to
// resetValue.
EditResult Vec3(const char* label, std::array<float, 3>& value, float resetValue = 0.0f, const FloatSettings& settings = {});
// Vec3's value alone, for a row the caller started (see Row), as wide as the next item's width.
EditResult Vec3Value(std::array<float, 3>& value, float resetValue = 0.0f, const FloatSettings& settings = {});

EditResult Checkbox(const char* label, bool& value);

EditResult InputText(const char* label, std::string& value);
// hint is shown greyed out while the text is empty. With ImGuiInputTextFlags_EnterReturnsTrue,
// the result's isChanged is set when Enter is pressed rather than on every change.
EditResult TextValue(const char* id, std::string& value, const char* hint = nullptr, ImGuiInputTextFlags flags = ImGuiInputTextFlags_None);

// A choice from a list, such as an enum's values. index is the chosen item.
EditResult Combo(const char* label, int& index, std::span<const char* const> items);

// A color picker for a linear RGB color, such as a light's. Colors are picked and shown in
// sRGB, as in every other program, and converted to linear in and out. An HDR color may be
// made brighter than 1, as an emissive color may.
EditResult LinearColor(const char* label, std::array<float, 3>& value, bool isHdr = false);

// Icons. Regular icons need nothing of their own: they are text, merged into the interface
// font (see Icons.h). A duotone icon (see DuotoneIcons.h) is two glyphs of its own font drawn
// on top of each other, so it is drawn by these.

// Draws a duotone icon size pixels square, with its top left corner at topLeft: its
// background layer in backgroundColor, then its outlines over it in foregroundColor.
void DrawIcon(ImDrawList& drawList, ImVec2 topLeft, float size, const DuotoneIcon& icon, ImU32 foregroundColor, ImU32 backgroundColor);

// A duotone icon as an item of its own, in a square as tall as a frame (a button or a text
// field), in the theme's icon colors.
void Icon(const DuotoneIcon& icon);

// A square button showing a duotone icon, as tall as a frame, for toolbars. It has no
// background until it is hovered. The tooltip says what it does, since an icon alone may not.
// A selected button is filled with the accent, for a toggle that is on, or the chosen one of a
// set, such as the gizmo's operation. A button whose selected state means something more than
// that can be given a fill of its own.
struct IconButtonFill {
   ImVec4 color = Theme::Accent;
   ImVec4 hoveredColor = Theme::AccentHovered;
   ImVec4 activeColor = Theme::AccentActive;
};

bool IconButton(const char* id, const DuotoneIcon& icon, const char* tooltip, bool isSelected = false, const IconButtonFill& selectedFill = {});

}

}
