#pragma once

#include <imgui.h>

// The Pikzel mark and wordmark, drawn with ImGui's draw list.
//
// Both are made of nothing but straight-edged polygons (see docs/branding/README.md), so they
// are drawn from their geometry, in the units of their SVG viewBox, rather than from images.
// That keeps them sharp at any size and display scale, without an SVG rasteriser or a texture
// to load and upload, and the code shows how the mark is built.
//
// Sizes are in pixels: callers scale them with the _lp literal (see LogicalPixels.h).
namespace Pikzel::Branding {

// The size of the mark drawn height pixels tall. The height includes the stem's tail.
ImVec2 GetMarkSize(float height);

// Draws the mark, in its own colours, with its top left corner at topLeft.
void DrawMark(ImDrawList& drawList, ImVec2 topLeft, float height);

// The size of the wordmark drawn height pixels tall. The height runs from the top of the k and
// l to the bottom of the stem's tail.
ImVec2 GetWordmarkSize(float height);

// Draws the wordmark: the mark, as its "p", followed by "ikzel" in textColor. The mark keeps
// its own colours on any background; only the lettering changes with it.
void DrawWordmark(ImDrawList& drawList, ImVec2 topLeft, float height, ImU32 textColor);

}
