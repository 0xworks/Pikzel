// Draws Dear ImGui's triangles: textured, vertex-colored, alpha-blended 2D geometry.
//
// Dear ImGui describes everything it draws (text, frames, images) as triangles in screen
// pixels, with a texture coordinate and a color per vertex. Text samples glyphs from the font
// atlas; solid shapes sample a white texel in the same atlas, so a single shader covers both.
//
// Colors and the sRGB render target
// ---------------------------------
// ImGui's colors are sRGB values, as written in a theme or picked in a color editor. The
// swap chain's back buffers are sRGB, so the GPU encodes whatever the shader outputs as if it
// were linear. Passing ImGui's colors straight through would encode them twice and wash them
// out, so the vertex shader decodes them to linear first. Textures need no such step: an
// sRGB texture (such as an editor viewport's image) is decoded by the GPU when sampled, and
// the font atlas holds only coverage in its alpha channel.
//
// One side effect: blending now happens on linear values, where ImGui's own backends blend
// sRGB values. Partly transparent pixels, such as the anti-aliased edges of glyphs, come out
// slightly brighter over dark backgrounds, so text looks a touch heavier than in other ImGui
// programs. The alternative, a second, non-sRGB view of the back buffer, would keep ImGui's
// usual look but complicate the swap chain for little benefit.
//
// The register spaces must match the pipeline in ImGuiRenderer.cpp:
//
//   space0  push constants  (b0)        screen pixels to clip space
//   space1  descriptor set  (t0, s0)    the texture and its sampler

struct Constants {
   // clip = pixel * scale + translate. Maps the display rectangle to -1..+1, with y flipped
   // because ImGui's y grows downwards and clip space's grows upwards.
   float2 scale;
   float2 translate;
};

[[vk::push_constant]] ConstantBuffer<Constants> g_Constants : register(b0, space0);
Texture2D g_Texture : register(t0, space1);
SamplerState g_Sampler : register(s0, space1);

// The layout of ImDrawVert: position, texture coordinate, and four 8-bit color channels
// read as normalised values.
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
   // Alpha is coverage, not a color, so it stays as it is.
   output.color = float4(SrgbToLinear(input.color.rgb), input.color.a);
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input) : SV_Target {
   return input.color * g_Texture.Sample(g_Sampler, input.uv);
}
