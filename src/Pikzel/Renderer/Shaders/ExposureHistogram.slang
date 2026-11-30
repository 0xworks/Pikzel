// The histogram automatic exposure is measured from (see Renderer/AutoExposure.h): how many of
// the HDR image's pixels fall into each of 256 bins of log2 luminance.
//
//   Clear       one group of 256 threads sets every bin to 0
//   Accumulate  one thread per pixel adds it to its bin
//
// Adding to the histogram in memory from every pixel would have hundreds of thousands of threads
// contend for 256 counters, mostly the same few, since neighbouring pixels are alike. So each
// group of 16 x 16 pixels first builds a histogram of its own in group shared memory, which is
// fast and contended only by the group, and then adds each non-empty bin to the histogram in
// memory once. A group has exactly as many threads as there are bins, so each thread clears and
// then adds one bin.
//
// The histogram is a 256 x 1 texture of 32-bit unsigned integers rather than a buffer, because
// the renderer copies textures, not buffers, into memory the CPU can read
// (CommandList::CopyTextureToBuffer). Atomic adds to R32_UINT textures are supported everywhere.
//
// Both entry points use the same layout, which must match the histogram pipelines in
// SceneRenderer.cpp:
//
//   space0  push constants  (b0)  HistogramConstants
//   space1  descriptor set  (u0)  the histogram
//                           (t0)  the view's HDR image

static const uint s_BinCount = 256;

// Must match ExposureHistogramConstants in SceneRenderer.cpp.
struct HistogramConstants {
   // The log2 luminance where bin 0 starts, and the bins per stop: ExposureHistogramMinLog2 and
   // ExposureHistogramBinCount over the range, in AutoExposure.h.
   float minLog2;
   float binsPerLog2;
};

[[vk::push_constant]] ConstantBuffer<HistogramConstants> g_Constants : register(b0, space0);
[format("r32ui")] RWTexture2D<uint> g_Histogram : register(u0, space1);
Texture2D<float4> g_Scene : register(t0, space1);

groupshared uint s_Bins[s_BinCount];

// Matches GetExposureHistogramBin in AutoExposure.cpp. Black pixels, and NaNs, which fail the
// comparison, go into bin 0. The rest are clamped into range; with the range covering all of
// half precision, only infinities need it.
uint BinOf(float luminance) {
   if (!(luminance > 0.0)) {
      return 0;
   }
   const float position = (log2(luminance) - g_Constants.minLog2) * g_Constants.binsPerLog2;
   return uint(clamp(position, 0.0, float(s_BinCount - 1)));
}

[shader("compute")]
[numthreads(256, 1, 1)]
void Clear(uint3 id : SV_DispatchThreadID) {
   g_Histogram[uint2(id.x, 0)] = 0;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void Accumulate(uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex) {
   s_Bins[index] = 0;
   GroupMemoryBarrierWithGroupSync();

   uint width, height;
   g_Scene.GetDimensions(width, height);
   if (id.x < width && id.y < height) {
      // Rec. 709 luminance: the scene's colors are linear Rec. 709 (sRGB) primaries.
      const float3 color = g_Scene.Load(int3(id.xy, 0)).rgb;
      const float luminance = dot(color, float3(0.2126, 0.7152, 0.0722));
      InterlockedAdd(s_Bins[BinOf(luminance)], 1);
   }
   GroupMemoryBarrierWithGroupSync();

   const uint count = s_Bins[index];
   if (count != 0) {
      InterlockedAdd(g_Histogram[uint2(index, 0)], count);
   }
}
