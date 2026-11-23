// Draws a grid on the world's ground plane (y = 0), over the viewport's image, with the X and
// Z axes picked out in their colors.
//
// The plane
// ---------
// The grid is infinite, so there is no mesh. A fullscreen triangle visits every pixel, and
// each pixel finds where its ray meets the plane. Running a clip-space point (x, y, depth)
// back through the inverse view-projection gives a homogeneous world point that is linear in
// depth:
//
//    H(depth) = A + depth * B,   A = (x, y, 0, 1) * M^-1,   B = row 2 of M^-1
//
// The point lies on the plane where H.y = 0, so depth = -A.y / B.y. That depth is also what
// the pixel writes to the depth buffer, so the scene's own geometry hides the grid where it is
// in front, with no need for the camera's position or the projection's parameters. Only depths
// in (0, 1] are in view: 0 is the horizon, infinitely far away (see Camera.h on reversed-Z),
// and above 1 the plane is nearer than the near plane.
//
// A floor lying on the plane (say a scene's ground at y = 0) has the same depth, give or take
// rounding: the rasterizer interpolates the floor's depth from its vertices, while the grid
// works it out per pixel, so the two disagree by tiny amounts that flip from pixel to pixel and
// the grid flickers in and out (z-fighting). The grid therefore pulls its depth slightly toward
// the camera. With the reversed, infinite-far projection, depth = near / distance, so scaling
// the depth by (1 + bias) brings the point in to distance / (1 + bias): a bias relative to the
// distance, matching the depth buffer's precision, which is also relative. The grid then draws
// over a coplanar floor, and over anything less than about bias * distance above the plane
// (0.5 mm at a metre, 5 mm at ten).
//
// The lines
// ---------
// Lines follow Ben Golus's "pristine grid" (see PristineGridLines in
// Renderer/Shaders/GridPattern.slang, which materials with a grid pattern share): each line keeps
// a fixed width in world units, and fades to a flat tone where its cells shrink below a couple of
// pixels, rather than aliasing into moire.
//
// The register spaces must match the pipeline in ViewportGrid.cpp:
//
//   space0  push constants  (b0)   the inverse view-projection and the colors

import GridPattern;

struct GridConstants {
   // From clip space to the grid's space: world space, unless the grid has been moved (see
   // ViewportGrid::Render). Everything below calls the grid's space "world".
   float4x4 inverseViewProjection;
   // Linear, with alpha; the target is sRGB, so the GPU encodes it on output.
   float4 minorColor;
   float4 majorColor;
   // The X axis is the line z = 0; the Z axis the line x = 0.
   float4 axisXColor;
   float4 axisZColor;
};

[[vk::push_constant]] ConstantBuffer<GridConstants> g_Constants : register(b0, space0);

// One minor line per world unit, and a major line every ten.
static const float s_MinorCellSize = 1.0;
static const float s_MajorCellSize = 10.0;
// Line widths, as fractions of their cells: 2 cm minor lines, 3 cm major lines and 6 cm axes.
static const float s_MinorLineWidth = 0.02 / s_MinorCellSize;
static const float s_MajorLineWidth = 0.03 / s_MajorCellSize;
static const float s_AxisLineWidth = 0.06 / s_MajorCellSize;

// How far the grid pulls its depth toward the camera, relative to the distance (see above).
static const float s_DepthBias = 5.0e-4;

struct VertexOutput {
   float4 position : SV_Position;
   float2 clipPosition : TEXCOORD0;
};

struct FragmentOutput {
   float4 color : SV_Target;
   float depth : SV_Depth;
};

[shader("vertex")]
VertexOutput VertexMain(uint vertexId : SV_VertexID) {
   // One triangle covering the screen, as in Skybox.slang.
   const float2 position = float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0;
   VertexOutput output;
   output.position = float4(position, 0.0, 1.0);
   output.clipPosition = position;
   return output;
}

// Standard "over" compositing of straight (not premultiplied) colors.
float4 Over(const float4 top, const float4 bottom) {
   const float alpha = top.a + bottom.a * (1.0 - top.a);
   if (alpha <= 0.0) {
      return float4(0.0, 0.0, 0.0, 0.0);
   }
   const float3 color = (top.rgb * top.a + bottom.rgb * bottom.a * (1.0 - top.a)) / alpha;
   return float4(color, alpha);
}

[shader("fragment")]
FragmentOutput FragmentMain(VertexOutput input) {
   const float4 a = mul(float4(input.clipPosition, 0.0, 1.0), g_Constants.inverseViewProjection);
   const float4 b = g_Constants.inverseViewProjection[2];
   const float depth = -a.y / b.y;
   const float4 h = a + depth * b;
   const float2 world = h.xz / h.w;

   // Everything that takes derivatives comes before the discard below, so that neighbouring
   // pixels are all still running when the derivatives are taken.
   const float minor = PristineGrid(world / s_MinorCellSize, s_MinorLineWidth);
   const float2 majorUv = world / s_MajorCellSize;
   const float major = PristineGrid(majorUv, s_MajorLineWidth);
   // The axis lines are the major lines through 0, kept only within half a major cell of it.
   const float2 axisLines = PristineGridLines(majorUv, float2(s_AxisLineWidth, s_AxisLineWidth));
   const float2 isNearAxis = select(abs(majorUv) < 0.5, 1.0, 0.0);
   // x measures the lines of constant x, so the line x = 0, the Z axis; y the X axis.
   const float axisZ = axisLines.x * isNearAxis.x;
   const float axisX = axisLines.y * isNearAxis.y;

   if (!(depth > 0.0 && depth <= 1.0)) {
      discard;
   }

   float4 color = float4(g_Constants.minorColor.rgb, g_Constants.minorColor.a * minor);
   color = Over(float4(g_Constants.majorColor.rgb, g_Constants.majorColor.a * major), color);
   color = Over(float4(g_Constants.axisXColor.rgb, g_Constants.axisXColor.a * axisX), color);
   color = Over(float4(g_Constants.axisZColor.rgb, g_Constants.axisZColor.a * axisZ), color);

   FragmentOutput output;
   output.color = color;
   // Can push depths just past 1, but those are clamped to the depth range like any other.
   output.depth = depth * (1.0 + s_DepthBias);
   return output;
}
