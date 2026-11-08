// Draws an outline around the selected entities, over the viewport's image.
//
// The input is a mask: an integer texture the size of the viewport, nonzero wherever a
// selected entity's mesh covers the pixel (see SceneRenderer::RenderEntityMask). A fullscreen
// triangle visits every pixel. Pixels inside the mask are left alone, so the entity itself is
// not covered; a pixel outside it is part of the outline if a pixel inside lies within the
// outline's width. The distance to the nearest such pixel gives the outline a soft, one pixel
// edge rather than a jagged one.
//
// Searching a square of (2w + 1)^2 pixels costs little for the few pixels wide an outline is.
// For wide outlines, a jump flood would find the nearest inside pixel in log2(w) passes
// instead.
//
// The register spaces must match the pipeline in SelectionOutline.cpp:
//
//   space0  push constants  (b0)   the outline's color and width
//   space1  descriptor set  (t0)   the mask

struct OutlineConstants {
   // Linear, with alpha; the target is sRGB, so the GPU encodes it on output.
   float4 color;
   // In pixels of the target.
   float width;
};

[[vk::push_constant]] ConstantBuffer<OutlineConstants> g_Constants : register(b0, space0);
Texture2D<uint> g_Mask : register(t0, space1);

[shader("vertex")]
float4 VertexMain(uint vertexId : SV_VertexID) : SV_Position {
   // One triangle covering the screen, as in Skybox.slang.
   const float2 position = float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0;
   return float4(position, 0.0, 1.0);
}

[shader("fragment")]
float4 FragmentMain(float4 position : SV_Position) : SV_Target {
   const int2 pixel = int2(position.xy);
   if (g_Mask.Load(int3(pixel, 0)) != 0) {
      discard;
   }

   uint width;
   uint height;
   g_Mask.GetDimensions(width, height);
   const int2 lastPixel = int2(width, height) - 1;

   // The squared distance to the nearest pixel inside the mask, within reach. Neighbours are
   // clamped to the texture rather than read out of bounds, which graphics APIs do not all
   // define; repeating the edge pixel finds the same nearest inside pixel.
   const int reach = int(ceil(g_Constants.width));
   int nearest = (reach + 1) * (reach + 1);
   for (int y = -reach; y <= reach; ++y) {
      for (int x = -reach; x <= reach; ++x) {
         const int2 neighbour = clamp(pixel + int2(x, y), int2(0, 0), lastPixel);
         if (g_Mask.Load(int3(neighbour, 0)) != 0) {
            nearest = min(nearest, x * x + y * y);
         }
      }
   }

   // Full strength up to the outline's width, fading to nothing over the next pixel.
   const float coverage = saturate(g_Constants.width + 0.5 - sqrt(float(nearest)));
   if (coverage <= 0.0) {
      discard;
   }
   return float4(g_Constants.color.rgb, g_Constants.color.a * coverage);
}
