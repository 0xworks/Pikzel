// Draws the game's UI (see UI/UiDrawList.h): textured, vertex-coloured, alpha-blended quads in
// the target's pixels, over the finished, tone-mapped image.
//
// Two ways of drawing, chosen per draw command:
//
//  - Image: the texture times the vertex colour. Rectangles sample a white texture, images their
//    own.
//  - Distance field: text. The texture is a font's atlas, whose texels hold the distance to the
//    nearest glyph outline rather than coverage (see UI/Font.h). The edge is where the filtered
//    distance crosses 0.5. fwidth says how much the distance changes across one pixel of the
//    target, so a smoothstep that wide anti-aliases the edge by one pixel at any magnification:
//    a glyph drawn ten times larger than its atlas is still sharp, its edge still a pixel soft.
//
// An outline is the same glyph thresholded further out, at outlineEdge, in the outline colour,
// with the fill composited over it.
//
// Colours
// -------
// Vertex colours arrive as 8-bit sRGB values (see PackUiColor), so the vertex shader decodes
// them to linear, which the sRGB target encodes back as it is written. Blending therefore happens
// on linear values, as in ImGui.slang, which makes anti-aliased edges a touch lighter than an
// image editor blending sRGB values would show them. The outline colour arrives as linear floats.
//
// The register spaces must match the pipeline in UiRenderer.cpp:
//
//   space0  push constants  (b0)        pixels to clip space, and the command's mode
//   space1  descriptor set  (t0, s0)    the texture and its sampler

static const uint ModeImage = 0;
static const uint ModeDistanceField = 1;

struct Constants {
   // clip = pixel * scale + translate.
   float2 scale;
   float2 translate;
   // The outline's colour, linear, with its alpha; unused without an outline.
   float4 outlineColor;
   uint mode;
   // The field value of the outline's outer edge: 0.5 for none, less for an outline.
   float outlineEdge;
   float2 padding;
};

[[vk::push_constant]] ConstantBuffer<Constants> g_Constants : register(b0, space0);
Texture2D g_Texture : register(t0, space1);
SamplerState g_Sampler : register(s0, space1);

// The layout of UiVertex.
struct VertexInput {
   [[vk::location(0)]] float2 position : POSITION;
   [[vk::location(1)]] float2 uv : TEXCOORD0;
   [[vk::location(2)]] float4 color : COLOR;
};

struct VertexOutput {
   float4 position : SV_Position;
   float2 uv : TEXCOORD0;
   float4 color : COLOR;
};

// The sRGB transfer function, inverted: from an encoded value in 0..1 to linear light.
float3 SrgbToLinear(float3 value) {
   const float3 low = value / 12.92;
   const float3 high = pow((value + 0.055) / 1.055, 2.4);
   return select(value <= 0.04045, low, high);
}

[shader("vertex")]
VertexOutput VertexMain(VertexInput input) {
   VertexOutput output;
   output.position = float4(input.position * g_Constants.scale + g_Constants.translate, 0.0, 1.0);
   output.uv = input.uv;
   output.color = float4(SrgbToLinear(input.color.rgb), input.color.a);
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input) : SV_Target {
   const float4 texel = g_Texture.Sample(g_Sampler, input.uv);
   if (g_Constants.mode == ModeImage) {
      return input.color * texel;
   }

   const float distance = texel.r;
   // Half a pixel's change in distance either side of an edge. The floor keeps a glyph seen
   // exactly edge-on, where the field does not change across the pixel, from dividing by zero.
   const float halfWidth = max(fwidth(distance) * 0.5, 1.0e-4);
   const float fill = smoothstep(0.5 - halfWidth, 0.5 + halfWidth, distance) * input.color.a;
   if (g_Constants.outlineEdge >= 0.5) {
      return float4(input.color.rgb, fill);
   }

   // The fill over the outline: alpha compositing, "over", of two coverages.
   const float edge = g_Constants.outlineEdge;
   const float outline = smoothstep(edge - halfWidth, edge + halfWidth, distance) * g_Constants.outlineColor.a;
   const float alpha = fill + outline * (1.0 - fill);
   const float3 color = (input.color.rgb * fill + g_Constants.outlineColor.rgb * outline * (1.0 - fill)) / max(alpha, 1.0e-4);
   return float4(color, alpha);
}
