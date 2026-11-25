#pragma once

#include <imgui.h>

#include <cstdint>

// The editor's look: colors, sizes and fonts, defined in one place.
//
// Every panel draws with Dear ImGui, which reads its colors and spacing from a global
// ImGuiStyle. ApplyStyle() fills that style, so ImGui's own widgets already match.
// What ImGuiStyle has no slot for (the colors of the X/Y/Z axes, warning text, and so on) is
// named here instead. Editor code uses these names, never literal colors, so the whole editor
// can be restyled from this file, and the same thing always looks the same wherever it
// appears.
//
// Colors are sRGB, as written in any color picker. The ImGui renderer converts them to linear
// for the sRGB back buffer (see ImGui.slang).
//
// Sizes are written in logical pixels, with the _lp literal (see LogicalPixels.h), so they
// follow the display's scale setting.
namespace Pikzel::Theme {

constexpr ImVec4
FromRgb(const uint32_t rgb, const float alpha = 1.0f) {
   return {
      static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
      static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
      static_cast<float>(rgb & 0xFF) / 255.0f,
      alpha,
   };
}

constexpr ImVec4
WithAlpha(ImVec4 color, const float alpha) {
   color.w = alpha;
   return color;
}

// The palette. Backgrounds go from darkest (behind everything) to lightest (controls).
inline constexpr ImVec4 Background0 = FromRgb(0x18191C);
inline constexpr ImVec4 Background1 = FromRgb(0x202124);
inline constexpr ImVec4 Background2 = FromRgb(0x2A2B2F);
inline constexpr ImVec4 Background3 = FromRgb(0x35363B);
inline constexpr ImVec4 Background4 = FromRgb(0x414248);
inline constexpr ImVec4 Border = FromRgb(0x0F1012);

inline constexpr ImVec4 Text = FromRgb(0xDCDDE0);
inline constexpr ImVec4 TextMuted = FromRgb(0x8B8D93);
inline constexpr ImVec4 TextDisabled = FromRgb(0x5E6066);

// The colours of the Pikzel mark (see docs/branding/README.md): the stem, then the cube's top,
// left and right faces. The logo is drawn in these (see Branding.h), and the accent is taken
// from them, so the editor carries the brand without the logo having to be on screen.
inline constexpr ImVec4 BrandCoral = FromRgb(0xF97066);
inline constexpr ImVec4 BrandIndigoLight = FromRgb(0xA5B4FC);
inline constexpr ImVec4 BrandIndigo = FromRgb(0x6366F1);
inline constexpr ImVec4 BrandIndigoDark = FromRgb(0x4F46E5);

// The accent marks what is selected, active or focused: the brand indigo, a step lighter when
// hovered and a step darker when pressed. The hovered shade sits between the cube's left face
// and its top.
inline constexpr ImVec4 Accent = BrandIndigo;
inline constexpr ImVec4 AccentHovered = FromRgb(0x818CF8);
inline constexpr ImVec4 AccentActive = BrandIndigoDark;

// Coral, the brand's other colour, is kept to a few places, so that it keeps a meaning: what
// is being worked on right now (the selection in the viewport, the field being edited), and
// that the scene is playing. It is never used for warnings or errors, which have their own
// colours below. It is close to the X axis red, but lighter and pinker, and the places it is
// used are lines and fills that are never next to an axis handle for long.

// The outline around the selection in the viewport. 3D tools differ here: Blender, for one,
// outlines in orange, with the active object lighter. Coral stands out against most scenes as
// well, carries the brand, and differs from the accent used for selection in lists.
inline constexpr ImVec4 SelectionOutline = BrandCoral;

// The border around a property field while it is being dragged or typed into. ImGui has no
// colour for an active frame's border, so Widgets draws it (see there). Only the one field in
// use has it, so it says which value is changing without adding borders everywhere else.
inline constexpr ImVec4 EditingOutline = BrandCoral;

// The border around the project card under the mouse in the launcher, drawn instead of
// changing the card's background, so a selected card keeps its accent while hovered.
inline constexpr ImVec4 HoverOutline = BrandCoral;

// The fill of the Stop button while the scene plays, a step lighter when hovered and darker
// when pressed. Coral rather than the accent, which the button had before, because it is the
// one state where editing would go to a scene that is about to be put back, so it should not
// look like any other selected toggle.
inline constexpr ImVec4 Playing = BrandCoral;
inline constexpr ImVec4 PlayingHovered = FromRgb(0xFB8F87);
inline constexpr ImVec4 PlayingActive = FromRgb(0xE5574D);

// The fill of the close button in the editor's title bar, when hovered and pressed. The red
// Windows uses for its own close button, so that the button is recognised and not mistaken for
// coral, which means something else here.
inline constexpr ImVec4 CloseHovered = FromRgb(0xC42B1C);
inline constexpr ImVec4 CloseActive = FromRgb(0x9E2216);

// The lines of the viewport's ground grid, drawn with some transparency (see ViewportGrid).
inline constexpr ImVec4 GridLine = FromRgb(0x9A9CA3);

// The usual axis colors: X red, Y green, Z blue. Used wherever a value is broken down by axis.
// Like the accent, each has a brighter hovered and a darker active (pressed) variant.
inline constexpr ImVec4 AxisX = FromRgb(0xC8413C);
inline constexpr ImVec4 AxisXHovered = FromRgb(0xE05A55);
inline constexpr ImVec4 AxisXActive = FromRgb(0xA83430);
inline constexpr ImVec4 AxisY = FromRgb(0x5AA03C);
inline constexpr ImVec4 AxisYHovered = FromRgb(0x72BA52);
inline constexpr ImVec4 AxisYActive = FromRgb(0x488530);
inline constexpr ImVec4 AxisZ = FromRgb(0x3C6EC8);
inline constexpr ImVec4 AxisZHovered = FromRgb(0x5588E0);
inline constexpr ImVec4 AxisZActive = FromRgb(0x305AA8);

// Log messages in the console: informational ones in a terminal green, so the console reads
// like a terminal. Warnings and errors use Warning and Error, and debug messages TextMuted.
inline constexpr ImVec4 ConsoleText = FromRgb(0x5FD068);

// Node title bars in the graph editor. Most nodes get a color worked out from their category
// (see GraphEditor.cpp); these are for nodes with no category, the nodes that bring values into
// a graph and take them out, and nodes of a type that is not known.
inline constexpr ImVec4 NodeHeader = FromRgb(0x3E4046);
inline constexpr ImVec4 NodeHeaderInput = FromRgb(0x3F5A2E);
inline constexpr ImVec4 NodeHeaderOutput = FromRgb(0x6A3A3C);
inline constexpr ImVec4 NodeHeaderUnknown = FromRgb(0x7A2A25);

// The two layers of a duotone icon (see Widgets::Icon). Phosphor draws the background layer
// at 20% of the outline's color; here it is the accent, so the icons carry the brand's indigo.
inline constexpr ImVec4 IconForeground = Text;
inline constexpr ImVec4 IconBackground = WithAlpha(Accent, 0.6f);

inline constexpr ImVec4 Warning = FromRgb(0xE6B43C);
inline constexpr ImVec4 Error = FromRgb(0xE65046);

// The base font size in pixels, at 100% display scale. Not written with _lp: ImGui scales
// font sizes itself, by style.FontScaleDpi.
inline constexpr float FontSize = 15.0f;

// Headings, such as the selected entity's name at the top of the properties panel.
inline constexpr float HeadingFontSize = 18.0f;

// Adds the editor's fonts to ImGui's font atlas: Noto Sans, the default for all text, with
// Phosphor's regular icons merged into it; Cascadia Mono, a monospaced font for the console;
// and Phosphor's duotone icons. Call once, before the first frame.
void LoadFonts();

// The monospaced font, for text that reads better with every character the same width, such
// as log messages. Draw with it inside a ScopedFont. Valid after LoadFonts(), for as long as
// the ImGui context exists.
ImFont* GetMonoFont();

// The font holding Phosphor's duotone icons (see DuotoneIcons.h), which are drawn with
// Widgets::Icon and Widgets::IconButton rather than as text.
ImFont* GetDuotoneIconFont();

// Sets ImGui's style (colors, sizes, font size) for a display whose content scale is
// contentScale (see Window::GetContentScale). Call before the first frame, and again
// between frames whenever the content scale changes.
//
// The style is rebuilt from scratch each time, with every size written in logical pixels, so
// nothing depends on the scale it had before.
void ApplyStyle(float contentScale);

}
