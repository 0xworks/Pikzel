#include "PikzelImGui/Theme.h"
#include "Pikzel/Core/Filesystem.h"
#include "PikzelImGui/LogicalPixels.h"

#include <filesystem>
#include <format>
#include <stdexcept>

namespace Pikzel::Theme {

namespace {

// The monospaced font. Fonts belong to ImGui's font atlas, which lives as long as the ImGui
// context; this only remembers which one it is. Like the context, it is used on the main
// thread only.
ImFont* s_MonoFont = nullptr;


// The duotone icon font, kept apart from the others: its glyphs have the same code points as
// the regular icons merged into the interface font.
ImFont* s_DuotoneIconFont = nullptr;


// Loads a font from the Fonts folder that the build copies next to the executable (see
// src/PikzelImGui/Resources/Fonts).
//
// ImGui rasterises glyphs on demand, at whatever size they are drawn, so one font file
// serves every size and display scale, and nothing needs rebuilding when the scale changes.
// Fonts are drawn at style.FontSizeBase (see ApplyStyle). The size given here, FontSize, is
// only the reference for the offsets and advances of fonts merged into this one (see
// LoadFonts): ImGui scales them by the size drawn over this size.
ImFont*
AddFont(const char* fileName, const ImFontConfig* config = nullptr) {
   const std::filesystem::path path = Filesystem::GetExecutableDirectory() / "Fonts" / fileName;
   if (!std::filesystem::exists(path)) {
      throw std::runtime_error(std::format("Editor font not found: '{}'", Filesystem::ToUtf8(path)));
   }
   // ImGui takes file names in UTF-8 on every platform.
   ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(Filesystem::ToUtf8(path).c_str(), FontSize, config);
   if (font == nullptr) {
      throw std::runtime_error(std::format("Failed to load editor font '{}'", Filesystem::ToUtf8(path)));
   }
   return font;
}


void
SetColors(ImGuiStyle& style) {
   ImVec4* colors = style.Colors;

   colors[ImGuiCol_Text] = Text;
   colors[ImGuiCol_TextDisabled] = TextDisabled;
   colors[ImGuiCol_TextSelectedBg] = WithAlpha(Accent, 0.35f);
   colors[ImGuiCol_TextLink] = AccentHovered;

   colors[ImGuiCol_WindowBg] = Background1;
   colors[ImGuiCol_ChildBg] = WithAlpha(Background1, 0.0f);
   colors[ImGuiCol_PopupBg] = Background2;
   colors[ImGuiCol_Border] = Border;
   colors[ImGuiCol_BorderShadow] = WithAlpha(Border, 0.0f);

   colors[ImGuiCol_FrameBg] = Background0;
   colors[ImGuiCol_FrameBgHovered] = Background3;
   colors[ImGuiCol_FrameBgActive] = Background4;

   colors[ImGuiCol_TitleBg] = Background0;
   colors[ImGuiCol_TitleBgActive] = Background0;
   colors[ImGuiCol_TitleBgCollapsed] = Background0;
   colors[ImGuiCol_MenuBarBg] = Background0;

   colors[ImGuiCol_ScrollbarBg] = WithAlpha(Background0, 0.0f);
   colors[ImGuiCol_ScrollbarGrab] = Background3;
   colors[ImGuiCol_ScrollbarGrabHovered] = Background4;
   colors[ImGuiCol_ScrollbarGrabActive] = TextDisabled;

   colors[ImGuiCol_CheckMark] = Accent;
   colors[ImGuiCol_CheckboxSelectedBg] = Background0;
   colors[ImGuiCol_SliderGrab] = Accent;
   colors[ImGuiCol_SliderGrabActive] = AccentActive;

   colors[ImGuiCol_Button] = Background3;
   colors[ImGuiCol_ButtonHovered] = Background4;
   colors[ImGuiCol_ButtonActive] = AccentActive;

   // Headers are tree nodes, selectables and collapsing headers; their selected state is the
   // accent, so selection looks the same in every panel.
   colors[ImGuiCol_Header] = WithAlpha(Accent, 0.55f);
   colors[ImGuiCol_HeaderHovered] = Background3;
   colors[ImGuiCol_HeaderActive] = WithAlpha(Accent, 0.75f);

   colors[ImGuiCol_Separator] = Border;
   colors[ImGuiCol_SeparatorHovered] = AccentHovered;
   colors[ImGuiCol_SeparatorActive] = Accent;

   colors[ImGuiCol_ResizeGrip] = WithAlpha(Background4, 0.0f);
   colors[ImGuiCol_ResizeGripHovered] = AccentHovered;
   colors[ImGuiCol_ResizeGripActive] = Accent;

   colors[ImGuiCol_InputTextCursor] = Text;

   colors[ImGuiCol_Tab] = Background0;
   colors[ImGuiCol_TabHovered] = Background3;
   colors[ImGuiCol_TabSelected] = Background1;
   colors[ImGuiCol_TabSelectedOverline] = Accent;
   colors[ImGuiCol_TabDimmed] = Background0;
   colors[ImGuiCol_TabDimmedSelected] = Background1;
   colors[ImGuiCol_TabDimmedSelectedOverline] = WithAlpha(Accent, 0.0f);

   colors[ImGuiCol_DockingPreview] = WithAlpha(Accent, 0.6f);
   colors[ImGuiCol_DockingEmptyBg] = Background0;

   colors[ImGuiCol_PlotLines] = TextMuted;
   colors[ImGuiCol_PlotLinesHovered] = AccentHovered;
   colors[ImGuiCol_PlotHistogram] = Accent;
   colors[ImGuiCol_PlotHistogramHovered] = AccentHovered;

   colors[ImGuiCol_TableHeaderBg] = Background2;
   colors[ImGuiCol_TableBorderStrong] = Border;
   colors[ImGuiCol_TableBorderLight] = Background2;
   colors[ImGuiCol_TableRowBg] = WithAlpha(Background0, 0.0f);
   colors[ImGuiCol_TableRowBgAlt] = WithAlpha(Background0, 0.25f);

   colors[ImGuiCol_TreeLines] = Background4;
   colors[ImGuiCol_DragDropTarget] = Accent;
   colors[ImGuiCol_DragDropTargetBg] = WithAlpha(Accent, 0.15f);
   colors[ImGuiCol_UnsavedMarker] = Text;
   colors[ImGuiCol_NavCursor] = Accent;
   colors[ImGuiCol_NavWindowingHighlight] = WithAlpha(Text, 0.7f);
   colors[ImGuiCol_NavWindowingDimBg] = WithAlpha(Background0, 0.6f);
   colors[ImGuiCol_ModalWindowDimBg] = WithAlpha(Background0, 0.6f);
}


// Every size in ImGuiStyle, in logical pixels. Each one is set here, including those left at
// ImGui's defaults, because the style is rebuilt from ImGuiStyle(), whose sizes are for 100%
// scale: one left out would not follow the display's scale.
//
// Slightly roomier than ImGui's defaults, with small rounding: an editor is dense, but should
// not feel cramped.
void
SetSizes(ImGuiStyle& style) {
   style.WindowPadding = {8_lp, 8_lp};
   style.WindowMinSize = {32_lp, 32_lp};
   style.WindowBorderHoverPadding = 4_lp;
   style.FramePadding = {6_lp, 4_lp};
   style.CellPadding = {6_lp, 3_lp};
   style.ItemSpacing = {6_lp, 5_lp};
   style.ItemInnerSpacing = {4_lp, 4_lp};
   style.TouchExtraPadding = {0_lp, 0_lp};
   style.IndentSpacing = 14_lp;
   style.ColumnsMinSpacing = 6_lp;
   style.ScrollbarSize = 12_lp;
   style.ScrollbarPadding = 2_lp;
   style.GrabMinSize = 10_lp;
   style.LogSliderDeadzone = 4_lp;
   style.TabMinWidthBase = 1_lp;
   style.TabMinWidthShrink = 80_lp;
   style.SeparatorTextPadding = {20_lp, 3_lp};
   style.DragDropTargetPadding = 3_lp;
   style.ColorMarkerSize = 3_lp;
   style.DisplayWindowPadding = {19_lp, 19_lp};
   style.DisplaySafeAreaPadding = {3_lp, 3_lp};

   style.WindowBorderSize = 1_lp;
   style.ChildBorderSize = 1_lp;
   style.PopupBorderSize = 1_lp;
   style.FrameBorderSize = 0_lp;
   style.ImageBorderSize = 0_lp;
   style.TabBorderSize = 0_lp;
   style.TabBarBorderSize = 1_lp;
   style.TabBarOverlineSize = 2_lp;
   style.TreeLinesSize = 1_lp;
   style.DragDropTargetBorderSize = 2_lp;
   style.InputTextCursorSize = 1_lp;
   style.SeparatorSize = 1_lp;
   style.SeparatorTextBorderSize = 1_lp;
   style.DockingSeparatorSize = 2_lp;

   style.WindowRounding = 0_lp;
   style.ChildRounding = 2_lp;
   style.FrameRounding = 2_lp;
   style.PopupRounding = 2_lp;
   style.ScrollbarRounding = 2_lp;
   style.GrabRounding = 2_lp;
   style.ImageRounding = 0_lp;
   style.TabRounding = 2_lp;
   style.TreeLinesRounding = 0_lp;
   style.MenuItemRounding = 0_lp;
   style.SelectableRounding = 0_lp;
   style.DragDropTargetRounding = 0_lp;

   // Not a size, but the size of the mouse cursor when ImGui draws it itself.
   style.MouseCursorScale = GetUiScale();

   // The button at the left of a dock node's tab bar opens ImGui's window menu: Hide Tab Bar
   // when the node holds one panel, or a list of its panels when it holds several.
   style.WindowMenuButtonPosition = ImGuiDir_Left;
   // Each panel's tab has its own close button; one for the whole dock node is redundant.
   style.DockingNodeHasCloseButton = false;
}

}


void
LoadFonts() {
   // Noto Sans is a proportional font made for screen text, whose digits are all the same
   // width, so numbers in the properties panel do not shift sideways as they change. The first font
   // added is ImGui's default.
   AddFont("NotoSans-Regular.ttf");

   // Phosphor's regular icons are merged into Noto Sans: ImGui looks a character up in each
   // font merged into an ImFont in turn. Icons can then go anywhere text does, in the same
   // string as a label (see Icons.h), and every widget that draws text can show one.
   //
   // Each icon is drawn in a square one em wide, with a little space around it, and centred
   // 0.42 em above the baseline. Noto Sans's capitals are centred 0.36 em above it, so the
   // icons are moved down the difference, to line up with the text beside them. Every icon is
   // given at least the full em of width, so that icons of different widths in a column of
   // menu items keep their labels aligned.
   ImFontConfig iconConfig;
   iconConfig.MergeMode = true;
   iconConfig.GlyphOffset.y = 0.065f * FontSize;
   iconConfig.GlyphMinAdvanceX = FontSize;
   AddFont("Phosphor.ttf", &iconConfig);

   s_MonoFont = AddFont("CascadiaMono-Regular.ttf");
   s_DuotoneIconFont = AddFont("Phosphor-Duotone.ttf");
}


ImFont*
GetMonoFont() {
   return s_MonoFont;
}


ImFont*
GetDuotoneIconFont() {
   return s_DuotoneIconFont;
}


void
ApplyStyle(const float contentScale) {
   ImGuiStyle& style = ImGui::GetStyle();
   style = ImGuiStyle();

   // FontScaleDpi comes first: it is the scale the _lp literal reads (see LogicalPixels.h).
   // ImGui applies it to the font size itself, so text is rasterised at the display's
   // resolution rather than enlarged after the fact.
   style.FontScaleDpi = contentScale;
   style.FontSizeBase = FontSize;

   SetColors(style);
   SetSizes(style);
}

}
