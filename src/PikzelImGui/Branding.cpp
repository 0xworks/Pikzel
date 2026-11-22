#include "PikzelImGui/Branding.h"
#include "PikzelImGui/Theme.h"

#include <array>
#include <cstddef>
#include <initializer_list>

namespace Pikzel::Branding {

namespace {

// The viewBoxes of docs/branding/logo.svg and wordmark.svg. The wordmark's starts above zero,
// to make room for the k, the l and the dot on the i, which rise above the cube.
constexpr ImVec2 s_MarkViewBoxMin = {0.0f, 0.0f};
constexpr ImVec2 s_MarkViewBoxSize = {102.0f, 150.0f};
constexpr ImVec2 s_WordmarkViewBoxMin = {0.0f, -34.0f};
constexpr ImVec2 s_WordmarkViewBoxSize = {394.0f, 184.0f};


// Maps points from viewBox units to the screen.
struct Transform {
   ImVec2 origin;
   ImVec2 viewBoxMin;
   float scale = 1.0f;

   ImVec2 operator()(const ImVec2 point) const {
      return {origin.x + (point.x - viewBoxMin.x) * scale, origin.y + (point.y - viewBoxMin.y) * scale};
   }
};


void
FillConvex(ImDrawList& drawList, const Transform& transform, const std::initializer_list<ImVec2> points, const ImU32 color) {
   std::array<ImVec2, 8> screenPoints;
   IM_ASSERT(points.size() <= screenPoints.size());
   std::size_t count = 0;
   for (const ImVec2 point : points) {
      screenPoints[count++] = transform(point);
   }
   drawList.AddConvexPolyFilled(screenPoints.data(), static_cast<int>(count), color);
}


// Filled as a polygon rather than with AddRectFilled, whose edges are not anti-aliased, so that
// it matches the rest of the lettering at sizes that put its edges between pixels.
void
FillRect(ImDrawList& drawList, const Transform& transform, const ImVec2 min, const ImVec2 max, const ImU32 color) {
   FillConvex(drawList, transform, {min, {max.x, min.y}, max, {min.x, max.y}}, color);
}


// An isometric cube: its silhouette is a hexagon with centre (x, y + halfHeight), and its top
// face meets the two side faces at that centre.
//
// ImGui anti-aliases each polygon's edges by fading them out over about a pixel. Where two
// faces share an edge, both fade there, and the background shows through the seam as a faint
// line. The hexagon is filled first, in the left face's colour, so what shows through the
// seams is the cube itself rather than whatever is behind it.
void
DrawCube(ImDrawList& drawList, const Transform& transform, const float x, const float top, const float halfWidth, const float topHeight, const float sideHeight) {
   const float middle = top + topHeight / 2.0f;
   const float centre = top + topHeight;
   const float bottom = centre + sideHeight;
   const float left = x - halfWidth;
   const float right = x + halfWidth;
   const float lowerCorner = middle + sideHeight;

   const ImU32 topColor = ImGui::GetColorU32(Theme::BrandIndigoLight);
   const ImU32 leftColor = ImGui::GetColorU32(Theme::BrandIndigo);
   const ImU32 rightColor = ImGui::GetColorU32(Theme::BrandIndigoDark);

   FillConvex(drawList, transform, {{x, top}, {right, middle}, {right, lowerCorner}, {x, bottom}, {left, lowerCorner}, {left, middle}}, leftColor);
   FillConvex(drawList, transform, {{x, top}, {right, middle}, {x, centre}, {left, middle}}, topColor);
   FillConvex(drawList, transform, {{left, middle}, {x, centre}, {x, bottom}, {left, lowerCorner}}, leftColor);
   FillConvex(drawList, transform, {{x, centre}, {right, middle}, {right, lowerCorner}, {x, bottom}}, rightColor);
}


// The mark, in viewBox units: a cube 80 wide, whose top face is 46 tall and whose sides are 52,
// with a stem 14 wide to its left. The stem's ends are cut at the slope of the cube's edges,
// 23/40, so it lies in the plane of the cube's left face.
void
DrawMarkGeometry(ImDrawList& drawList, const Transform& transform) {
   FillConvex(drawList, transform, {{0.0f, 10.35f}, {14.0f, 18.4f}, {14.0f, 150.0f}, {0.0f, 141.95f}}, ImGui::GetColorU32(Theme::BrandCoral));
   DrawCube(drawList, transform, 62.0f, 0.0f, 40.0f, 46.0f, 52.0f);
}

}


ImVec2
GetMarkSize(const float height) {
   const float scale = height / s_MarkViewBoxSize.y;
   return {s_MarkViewBoxSize.x * scale, height};
}


void
DrawMark(ImDrawList& drawList, const ImVec2 topLeft, const float height) {
   DrawMarkGeometry(drawList, {topLeft, s_MarkViewBoxMin, height / s_MarkViewBoxSize.y});
}


ImVec2
GetWordmarkSize(const float height) {
   const float scale = height / s_WordmarkViewBoxSize.y;
   return {s_WordmarkViewBoxSize.x * scale, height};
}


// The lettering is drawn with the same parts as the mark: strokes 14 wide, like the stem, tops
// cut at the stem's slope, and a small cube for the dot on the i.
//
// The z is concave, so it is filled as one concave polygon. The e has a hole, which ImGui's
// polygon fills cannot make, so it is built from overlapping rectangles instead. They overlap,
// rather than meet edge to edge, so that their anti-aliased edges fall on solid colour and
// leave no seams (see DrawCube).
void
DrawWordmark(ImDrawList& drawList, const ImVec2 topLeft, const float height, const ImU32 textColor) {
   const Transform transform = {topLeft, s_WordmarkViewBoxMin, height / s_WordmarkViewBoxSize.y};
   DrawMarkGeometry(drawList, transform);

   // i, and its dot
   FillConvex(drawList, transform, {{118.0f, 6.0f}, {132.0f, 14.05f}, {132.0f, 94.0f}, {118.0f, 94.0f}}, textColor);
   DrawCube(drawList, transform, 125.0f, -24.1f, 9.0f, 10.4f, 11.7f);

   // k: a stem and two arms
   FillConvex(drawList, transform, {{146.0f, -34.0f}, {160.0f, -25.95f}, {160.0f, 94.0f}, {146.0f, 94.0f}}, textColor);
   FillConvex(drawList, transform, {{160.0f, 46.5f}, {194.0f, 6.0f}, {212.0f, 6.0f}, {160.0f, 68.0f}}, textColor);
   FillConvex(drawList, transform, {{167.1f, 59.5f}, {176.1f, 48.8f}, {214.0f, 94.0f}, {196.0f, 94.0f}}, textColor);

   // z
   const std::array<ImVec2, 10> z = {
      transform({228.0f, 6.0f}),
      transform({290.0f, 6.0f}),
      transform({290.0f, 20.0f}),
      transform({246.0f, 80.0f}),
      transform({290.0f, 80.0f}),
      transform({290.0f, 94.0f}),
      transform({228.0f, 94.0f}),
      transform({228.0f, 80.0f}),
      transform({272.0f, 20.0f}),
      transform({228.0f, 20.0f}),
   };
   drawList.AddConcavePolyFilled(z.data(), static_cast<int>(z.size()), textColor);

   // e: the left side, the top, the upper right side, the bar across the middle and the bottom
   FillRect(drawList, transform, {304.0f, 6.0f}, {318.0f, 94.0f}, textColor);
   FillRect(drawList, transform, {304.0f, 6.0f}, {366.0f, 20.0f}, textColor);
   FillRect(drawList, transform, {352.0f, 6.0f}, {366.0f, 58.0f}, textColor);
   FillRect(drawList, transform, {304.0f, 44.0f}, {366.0f, 58.0f}, textColor);
   FillRect(drawList, transform, {304.0f, 80.0f}, {366.0f, 94.0f}, textColor);

   // l
   FillConvex(drawList, transform, {{380.0f, -34.0f}, {394.0f, -25.95f}, {394.0f, 94.0f}, {380.0f, 94.0f}}, textColor);
}

}
