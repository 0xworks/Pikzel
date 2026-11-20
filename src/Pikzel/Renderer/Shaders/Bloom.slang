// Bloom: the glow that spreads around bright light, as the eye's and a lens's optics scatter a
// little of every point's light over the image around it.
//
// This is the downsample and upsample chain Jorge Jimenez presented at SIGGRAPH 2014 ("Next
// Generation Post Processing in Call of Duty: Advanced Warfare"). A wide blur at full
// resolution would need hundreds of taps per pixel; a chain of ever smaller images reaches the
// same width in a handful of small passes:
//
//   DownsampleFirst   the view's HDR image  ->  bloom mip 0 (half its size)
//   Downsample        bloom mip N - 1        ->  bloom mip N
//   Upsample          bloom mip N + 1        ->  added to bloom mip N
//
// Each downsample halves the image with a 13-tap filter, so mip N is the scene blurred over
// about 2^(N+1) pixels. Upsampling then walks back up, blurring each level with a 3x3 tent and
// adding it to the level above, so mip 0 ends up holding the sum of every level: a sharp, bright
// core with a wide, faint skirt, much like a real lens's scattering. ToneMap.slang mixes that
// sum into the image. See "Bloom" in docs/SceneRenderer.md.
//
// Downsample also builds the scene colour chain, the blurred copies of the opaque scene that
// transmissive surfaces read (see "Scene colour" in docs/SceneRenderer.md).
//
// These are compute shaders, not full-screen draws: Texture has a storage view and a shader
// resource view of each single mip level, so a pass can write one level while reading another,
// whereas rendering into a mip level would need a render target view of each level, which
// Texture does not make. The upsample also reads the level it writes, to add to it, which a
// storage texture allows and a render target only would with blending.
//
// Every entry point uses the same layout, which must match the bloom pipelines in
// SceneRenderer.cpp:
//
//   space1  descriptor set  (u0)  the mip level written
//                           (t0)  the image read: the HDR image, or another bloom mip level
//                           (s0)  a bilinear sampler, clamped to the edge

// The format attribute tells Vulkan what is stored; D3D12 takes it from the view.
[format("rgba16f")] RWTexture2D<float4> g_Output : register(u0, space1);
Texture2D<float4> g_Input : register(t0, space1);
SamplerState g_Sampler : register(s0, space1);

// ------------------------------------------------------------------------------------
// Downsampling
// ------------------------------------------------------------------------------------

// Jimenez's 13-tap downsample. Thirteen bilinear samples of the input, at offsets of 0, 1 and 2
// of its texels around the output texel's centre, cover a 6x6 block of input texels. Read as
// five overlapping 4x4 boxes (four in the corners, one in the middle), they make a filter that
// is wide enough not to alias as the image halves, unlike a single 2x2 box, which lets bright
// pixels flicker as they move from one box to the next:
//
//   a . b . c
//   . j . k .
//   d . e . f
//   . l . m .
//   g . h . i
//
// The middle box (j, k, l, m) has half the weight, and the corner boxes an eighth each.
struct DownsampleTaps {
   float3 a, b, c, d, e, f, g, h, i, j, k, l, m;
};

// One bilinear sample of the input, offset from uv by whole input texels.
float3 ReadInput(Texture2D<float4> input, float2 uv, float2 texel, float x, float y) {
   return input.SampleLevel(g_Sampler, uv + float2(x, y) * texel, 0.0).rgb;
}

DownsampleTaps ReadDownsampleTaps(uint2 outputTexel) {
   uint outputWidth, outputHeight;
   g_Output.GetDimensions(outputWidth, outputHeight);
   uint inputWidth, inputHeight;
   g_Input.GetDimensions(inputWidth, inputHeight);
   const float2 uv = (float2(outputTexel) + 0.5) / float2(outputWidth, outputHeight);
   const float2 texel = 1.0 / float2(inputWidth, inputHeight);

   DownsampleTaps taps;
   taps.a = ReadInput(g_Input, uv, texel, -2.0, -2.0);
   taps.b = ReadInput(g_Input, uv, texel, 0.0, -2.0);
   taps.c = ReadInput(g_Input, uv, texel, 2.0, -2.0);
   taps.d = ReadInput(g_Input, uv, texel, -2.0, 0.0);
   taps.e = ReadInput(g_Input, uv, texel, 0.0, 0.0);
   taps.f = ReadInput(g_Input, uv, texel, 2.0, 0.0);
   taps.g = ReadInput(g_Input, uv, texel, -2.0, 2.0);
   taps.h = ReadInput(g_Input, uv, texel, 0.0, 2.0);
   taps.i = ReadInput(g_Input, uv, texel, 2.0, 2.0);
   taps.j = ReadInput(g_Input, uv, texel, -1.0, -1.0);
   taps.k = ReadInput(g_Input, uv, texel, 1.0, -1.0);
   taps.l = ReadInput(g_Input, uv, texel, -1.0, 1.0);
   taps.m = ReadInput(g_Input, uv, texel, 1.0, 1.0);
   return taps;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void Downsample(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const DownsampleTaps t = ReadDownsampleTaps(id.xy);
   // The five boxes' weights, spread over their taps: the shared taps sum to the same.
   float3 color = t.e * 0.125;
   color += (t.a + t.c + t.g + t.i) * 0.03125;
   color += (t.b + t.d + t.f + t.h) * 0.0625;
   color += (t.j + t.k + t.l + t.m) * 0.125;
   g_Output[id.xy] = float4(color, 1.0);
}

// A weight that shrinks as a color gets brighter, for Karis averaging (below). Luminance with
// Rec. 709 primaries, the engine's working space.
float KarisWeight(float3 color) {
   const float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
   return 1.0 / (1.0 + luminance);
}

// The first downsample, from the full-resolution HDR image, averages the five boxes with Karis'
// weights (Brian Karis, "Real Shading in Unreal Engine 4", 2013) instead of fixed ones: each box
// is weighted by 1 / (1 + its luminance), and the result normalised by the weights' sum.
//
// A single pixel far brighter than its neighbours (a specular highlight on a bump smaller than a
// pixel, say) would otherwise bloom into a large blob that flickers on and off as it moves, a
// "firefly". The weighting tames such outliers while leaving areas of even brightness alone. It
// is only needed here: after this pass, no texel stands for a single pixel any more. It does
// darken small bright features a little, which is why it is not used on every level.
[shader("compute")]
[numthreads(8, 8, 1)]
void DownsampleFirst(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const DownsampleTaps t = ReadDownsampleTaps(id.xy);
   const float3 boxes[5] = {
      (t.j + t.k + t.l + t.m) * 0.25,
      (t.a + t.b + t.d + t.e) * 0.25,
      (t.b + t.c + t.e + t.f) * 0.25,
      (t.d + t.e + t.g + t.h) * 0.25,
      (t.e + t.f + t.h + t.i) * 0.25,
   };
   const float boxWeights[5] = {0.5, 0.125, 0.125, 0.125, 0.125};
   float3 color = float3(0.0);
   float weightSum = 0.0;
   for (int box = 0; box < 5; ++box) {
      const float weight = boxWeights[box] * KarisWeight(boxes[box]);
      color += boxes[box] * weight;
      weightSum += weight;
   }
   g_Output[id.xy] = float4(color / weightSum, 1.0);
}

// ------------------------------------------------------------------------------------
// Upsampling
// ------------------------------------------------------------------------------------

// A 3x3 tent filter over the input (the smaller level), read with nine bilinear samples one
// input texel apart around the output texel's centre. The tent's weights (1 2 1 across, times
// the same down, over 16) blur the smaller level as it is enlarged, so its blocky texels do not
// show. ToneMap.slang repeats it for the last step, up to the full-size image.
float3 SampleTent(Texture2D<float4> input, float2 uv) {
   uint width, height;
   input.GetDimensions(width, height);
   const float2 texel = 1.0 / float2(width, height);
   float3 color = ReadInput(input, uv, texel, 0.0, 0.0) * 4.0;
   color += (ReadInput(input, uv, texel, -1.0, 0.0) + ReadInput(input, uv, texel, 1.0, 0.0) + ReadInput(input, uv, texel, 0.0, -1.0) + ReadInput(input, uv, texel, 0.0, 1.0)) * 2.0;
   color += ReadInput(input, uv, texel, -1.0, -1.0) + ReadInput(input, uv, texel, 1.0, -1.0) + ReadInput(input, uv, texel, -1.0, 1.0) + ReadInput(input, uv, texel, 1.0, 1.0);
   return color / 16.0;
}

// Adds the level below (the input), enlarged, to this level, which still holds its downsampled
// image. Done from the smallest level up, each level so becomes the sum of itself and every
// level below it.
[shader("compute")]
[numthreads(8, 8, 1)]
void Upsample(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float2 uv = (float2(id.xy) + 0.5) / float2(width, height);
   const float3 color = g_Output[id.xy].rgb + SampleTent(g_Input, uv);
   g_Output[id.xy] = float4(color, 1.0);
}
