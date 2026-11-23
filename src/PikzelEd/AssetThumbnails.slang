// Copies an image into one cell of the asset browser's thumbnail atlas (see AssetThumbnails.h).
//
// The pass's viewport is the cell, so the fullscreen triangle covers just the cell. The image is
// fitted inside it, keeping its proportions: the push constants give the part of the cell, in
// the cell's own 0 to 1 coordinates, that the image fills. Outside that part the cell is made
// transparent, so the tile the thumbnail is drawn on shows through around a wide or tall image.
//
// The register spaces must match the pipeline in AssetThumbnails.cpp:
//
//   space0  push constants  (b0)   where the image goes in the cell, and whether to keep alpha
//   space1  descriptor set  (t0)   the image
//                           (s0)   a linear sampler

struct BlitConstants {
   // The image's top left corner and size, as fractions of the cell.
   float2 offset;
   float2 scale;
   // 1 to keep the image's alpha, 0 to make it opaque. A texture's alpha is often not opacity
   // (it may hold roughness, or nothing), so textures are shown opaque.
   float isAlphaKept;
};

[[vk::push_constant]] ConstantBuffer<BlitConstants> g_Constants : register(b0, space0);
Texture2D g_Image : register(t0, space1);
SamplerState g_Sampler : register(s0, space1);

struct VertexOutput {
   float4 position : SV_Position;
   // 0 to 1 across the cell, top left to bottom right.
   float2 cellUv : TEXCOORD0;
};

[shader("vertex")]
VertexOutput VertexMain(uint vertexId : SV_VertexID) {
   // One triangle covering the viewport, as in Skybox.slang.
   const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
   VertexOutput output;
   output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
   output.cellUv = uv;
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input) : SV_Target {
   const float2 imageUv = (input.cellUv - g_Constants.offset) / g_Constants.scale;
   if (any(imageUv < 0.0) || any(imageUv > 1.0)) {
      return float4(0.0, 0.0, 0.0, 0.0);
   }
   // The image is up to four times the cell's size: a scene is rendered at four times (see
   // AssetThumbnails::RenderScene), and a texture's mips are chosen to be at most twice (see
   // RenderTexture). Four bilinear taps, each a quarter of a cell pixel from its centre, average
   // the image over the pixel: at four times, each tap lands between four texels, so together
   // they are an exact 4x4 box filter. Mips are not needed.
   const float2 pixel = float2(ddx(imageUv).x, ddy(imageUv).y) * 0.25;
   const float4 color = 0.25 * (g_Image.SampleLevel(g_Sampler, imageUv + float2(-pixel.x, -pixel.y), 0.0) + g_Image.SampleLevel(g_Sampler, imageUv + float2(pixel.x, -pixel.y), 0.0) + g_Image.SampleLevel(g_Sampler, imageUv + float2(-pixel.x, pixel.y), 0.0) + g_Image.SampleLevel(g_Sampler, imageUv + float2(pixel.x, pixel.y), 0.0));
   return float4(color.rgb, lerp(1.0, color.a, g_Constants.isAlphaKept));
}
