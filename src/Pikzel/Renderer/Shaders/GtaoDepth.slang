// The depth GTAO reads (see Gtao.slang): the depth prepass's depth turned into linear view-space
// depth, with a short mip chain.
//
//   LinearizeDepth    the prepass's depth  ->  view depth mip 0
//   DownsampleDepth   view depth mip N - 1  ->  view depth mip N
//
// Linear depth. The prepass stores reversed-Z depth, nearDistance / distance (see
// CreatePerspectiveMatrix). GTAO rebuilds a view-space position for every sample it reads, and
// needs the distance for that; storing it once saves every sample a division.
//
// Mips. Horizon samples far from the pixel read coarser levels, so that a wide search touches a
// few neighbouring texels of a small image instead of scattered texels of a large one, which is
// much kinder to the texture cache. Distant samples matter less precisely: they only have to say
// whether something sticks up out there.
//
// The layout must match the GTAO depth pipelines in SceneRenderer.cpp:
//
//   space0  push constants  (b0)  DepthConstants
//   space1  descriptor set  (u0)  the view depth mip level written
//                           (t0)  the prepass's depth, or the view depth level above

// Must match GtaoDepthConstants in SceneRenderer.cpp.
struct DepthConstants {
   // The camera's near distance, for turning reversed-Z depth back into a distance.
   float nearDistance;
   // GTAO's world-space radius (see DownsampleDepth).
   float radius;
};

// Pixels where nothing was drawn (depth 0, at infinity) get this view depth instead, which keeps
// later arithmetic finite. Far enough that GTAO treats them as open sky. Must match
// s_SkyViewDepth in Gtao.slang.
static const float s_SkyViewDepth = 1.0e6;

// How far, as a fraction of GTAO's radius, a depth may lie in front of the farthest of the four
// it is averaged with before it stops counting (see DownsampleDepth). The value XeGTAO uses.
static const float s_DownsampleFalloff = 0.75;

[[vk::push_constant]] ConstantBuffer<DepthConstants> g_Constants : register(b0, space0);
[format("r32f")] RWTexture2D<float> g_Output : register(u0, space1);
Texture2D<float> g_Input : register(t0, space1);

[shader("compute")]
[numthreads(8, 8, 1)]
void LinearizeDepth(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float depth = g_Input.Load(int3(id.xy, 0));
   g_Output[id.xy] = depth > 0.0 ? min(g_Constants.nearDistance / depth, s_SkyViewDepth) : s_SkyViewDepth;
}

// Each texel of the smaller level stands for four of the level above. Where the four lie on one
// surface, their average is right. Where they straddle an edge, an average would invent a depth
// between the two surfaces, floating in mid-air, that GTAO would take for an occluder; taking
// the nearest would make the edge's occluder bigger than it is. So the four are averaged with
// weights that fall to 0 for depths more than a fraction of the radius in front of the farthest:
// across an edge, the result keeps the farther surface's depth, which errs towards less
// occlusion. This is the filter XeGTAO uses, with a linear falloff in place of its quadratic.
[shader("compute")]
[numthreads(8, 8, 1)]
void DownsampleDepth(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   uint inputWidth, inputHeight;
   g_Input.GetDimensions(inputWidth, inputHeight);
   const int2 last = int2(inputWidth, inputHeight) - 1;
   const int2 base = int2(id.xy) * 2;
   const float depths[4] = {
      g_Input.Load(int3(min(base, last), 0)),
      g_Input.Load(int3(min(base + int2(1, 0), last), 0)),
      g_Input.Load(int3(min(base + int2(0, 1), last), 0)),
      g_Input.Load(int3(min(base + int2(1, 1), last), 0)),
   };
   const float farthest = max(max(depths[0], depths[1]), max(depths[2], depths[3]));
   const float falloff = s_DownsampleFalloff * g_Constants.radius;
   float depthSum = 0.0;
   float weightSum = 0.0;
   for (int i = 0; i < 4; ++i) {
      const float weight = saturate(1.0 - (farthest - depths[i]) / falloff);
      depthSum += depths[i] * weight;
      weightSum += weight;
   }
   // The farthest always has weight 1, so weightSum is at least 1.
   g_Output[id.xy] = depthSum / weightSum;
}
