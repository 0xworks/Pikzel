#pragma once

#include <imgui.h>

#include <cmath>

// Logical pixels: sizes as they would be at 100% display scale.
//
// High-DPI displays are run at a scale setting (150% on a 4K monitor, say), and ImGui works in
// physical pixels, so every size the editor gives ImGui must be multiplied by that scale to
// look the same physical size on any display. The _lp literal does the multiplication where
// the size is written:
//
//    ImGui::SetNextItemWidth(60_lp);
//    const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
//
// This applies to sizes the editor writes as numbers. Sizes that come from ImGui itself
// (GetFrameHeight(), GetContentRegionAvail(), the style) are already in physical pixels, and
// zero is zero at any scale. Font sizes are the exception: ImGui scales those itself, by
// style.FontScaleDpi, so they are given at 100% and never written with _lp.
//
// The scale is read from style.FontScaleDpi, which Theme::ApplyStyle sets to the window's
// content scale. Sizes and text therefore always agree on the scale, and there is no second
// copy of it to keep in step.
//
// Results are rounded to whole pixels. ImGui draws edges on pixel boundaries only when sizes
// and positions are whole numbers; a 5 pixel spacing at 150% would otherwise be 7.5 pixels,
// and frames placed after it would have blurred edges.
namespace Pikzel {

// The display's scale setting: 1 at 100%, 1.5 at 150%, and so on.
inline float GetUiScale() {
   return ImGui::GetStyle().FontScaleDpi;
}


inline float operator""_lp(const long double logicalPixels) {
   return std::round(static_cast<float>(logicalPixels) * GetUiScale());
}


inline float operator""_lp(const unsigned long long logicalPixels) {
   return std::round(static_cast<float>(logicalPixels) * GetUiScale());
}

}
