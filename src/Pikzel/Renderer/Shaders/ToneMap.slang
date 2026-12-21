// Turns the scene's HDR image into what the display shows.
//
// The main pass draws into a 16-bit float target (see "HDR target" in SceneRenderer.h), in
// exposed scene values: radiance already multiplied by the camera's exposure, so that the
// values stay near 1 and well inside half precision's range, but not yet compressed into the
// display's 0-1. This pass reads each pixel once, tone maps it and writes it to the caller's
// target. That target is sRGB, so the GPU encodes the linear result as it is written.
//
// Tone mapping once at the end, rather than in every surface's fragment shader, is what makes
// blended surfaces correct (they blend light, not tone-mapped values), and is where
// post-processing slots in, before the curve is applied.
//
// Bloom (Bloom.slang) is mixed in here rather than in a pass of its own. This pass already
// reads every pixel of the HDR image; a separate pass would read it again and write it back,
// a full-size round trip through memory for one lerp, and the HDR image would have to be a
// storage texture or rendered into a second time.
//
// A single triangle covers the screen, as for the skybox. Each pixel reads its own texel of
// the HDR image with Load, when the target and the HDR image are the same size; the bloom
// image is half that size, and is sampled. A view drawn at a lower render scale (see "Render
// scale" in docs/SceneRenderer.md) has a smaller HDR image, which is enlarged here (see
// SampleSceneScaled).
//
// The register spaces must match the tone mapping pipeline in SceneRenderer.cpp:
//
//   space0  push constants  (b0)   ToneMapConstants
//   space1  descriptor set  (t0)   the HDR image
//                           (t1)   the bloom image (mip 0 of the bloom chain)
//                           (t2)   the ambient occlusion (see Gtao.slang), for its debug view
//                           (s0)   a bilinear sampler, clamped to the edge

// Must match ToneMapConstants in SceneRenderer.cpp.
struct ToneMapConstants {
   // The caller's target's width and height, in pixels.
   float2 targetSize;
   // How much of the image is replaced by bloom, from 0 (none: the bloom image is not read,
   // and may hold anything) to 1.
   float bloomStrength;
   // What the bloom image is multiplied by: 1 over the number of levels summed into it, which
   // turns the sum into an average (see BloomMix).
   float bloomScale;
   // Not 0: show the ambient occlusion alone, as grey, in place of the scene.
   uint isAmbientOcclusionViewEnabled;
   // Not 0: the HDR image is smaller than the target, and has to be enlarged.
   uint isScaled;
   // Not 0: enlarge the bloom image with the tent filter, rather than one bilinear lookup.
   uint isBloomFilterWide;
};

[[vk::push_constant]] ConstantBuffer<ToneMapConstants> g_Constants : register(b0, space0);

Texture2D<float4> g_Scene : register(t0, space1);
Texture2D<float4> g_Bloom : register(t1, space1);
Texture2D<float> g_AmbientOcclusion : register(t2, space1);
SamplerState g_Sampler : register(s0, space1);

// The HDR image enlarged to the target's size with a Catmull-Rom filter: a cubic curve through the
// texels, whose weights go slightly negative on either side. That keeps edges crisper than
// bilinear filtering, which only ever averages.
//
// The filter covers 4x4 texels. One bilinear lookup can fetch two neighbours in each direction,
// weighted by where between them it is placed, so the two middle rows and columns merge into one,
// leaving 3x3 lookups; the four corners weigh next to nothing and are left out, as in Jimenez's
// "Filmic SMAA" (2016), leaving five.
//
// Negative weights overshoot beside strong edges, and in an HDR image an edge can be the sun's: a
// dark, even negative, ring. So the result is kept within the range of what was read.
float3 SampleSceneScaled(float2 uv) {
   float width, height;
   g_Scene.GetDimensions(width, height);
   const float2 size = float2(width, height);
   const float2 position = uv * size;
   // The centre of the texel up and to the left, and how far the position is from it to the next.
   const float2 center = floor(position - 0.5) + 0.5;
   const float2 f = position - center;
   // The weights of the four texels in a row, from the one before center to the second after it.
   const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
   const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
   const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
   const float2 w3 = f * f * (-0.5 + 0.5 * f);
   const float2 w12 = w1 + w2;
   const float2 uv0 = (center - 1.0) / size;
   const float2 uv12 = (center + w2 / w12) / size;
   const float2 uv3 = (center + 2.0) / size;

   const float3 middle = g_Scene.SampleLevel(g_Sampler, uv12, 0.0).rgb;
   const float3 up = g_Scene.SampleLevel(g_Sampler, float2(uv12.x, uv0.y), 0.0).rgb;
   const float3 left = g_Scene.SampleLevel(g_Sampler, float2(uv0.x, uv12.y), 0.0).rgb;
   const float3 right = g_Scene.SampleLevel(g_Sampler, float2(uv3.x, uv12.y), 0.0).rgb;
   const float3 down = g_Scene.SampleLevel(g_Sampler, float2(uv12.x, uv3.y), 0.0).rgb;

   const float middleWeight = w12.x * w12.y;
   const float upWeight = w12.x * w0.y;
   const float leftWeight = w0.x * w12.y;
   const float rightWeight = w3.x * w12.y;
   const float downWeight = w12.x * w3.y;
   const float3 sum = middle * middleWeight + up * upWeight + left * leftWeight + right * rightWeight + down * downWeight;
   const float3 color = sum / (middleWeight + upWeight + leftWeight + rightWeight + downWeight);
   const float3 lowest = min(middle, min(min(up, down), min(left, right)));
   const float3 highest = max(middle, max(max(up, down), max(left, right)));
   return clamp(color, lowest, highest);
}

// The bloom image enlarged to the target's size with the same 3x3 tent filter Bloom.slang's
// upsample uses, so the last step up is as smooth as the others.
//
// The narrow filter, for slower GPUs, is a single bilinear lookup. This pass runs at the target's
// full size whatever the render scale, so its lookups are among the few costs that scale does not
// lower.
float3 SampleBloom(float2 uv) {
   if (g_Constants.isBloomFilterWide == 0) {
      return g_Bloom.SampleLevel(g_Sampler, uv, 0.0).rgb;
   }
   uint width, height;
   g_Bloom.GetDimensions(width, height);
   const float2 texel = 1.0 / float2(width, height);
   float3 color = g_Bloom.SampleLevel(g_Sampler, uv, 0.0).rgb * 4.0;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(-texel.x, 0.0), 0.0).rgb * 2.0;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(texel.x, 0.0), 0.0).rgb * 2.0;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(0.0, -texel.y), 0.0).rgb * 2.0;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(0.0, texel.y), 0.0).rgb * 2.0;
   color += g_Bloom.SampleLevel(g_Sampler, uv - texel, 0.0).rgb;
   color += g_Bloom.SampleLevel(g_Sampler, uv + texel, 0.0).rgb;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(texel.x, -texel.y), 0.0).rgb;
   color += g_Bloom.SampleLevel(g_Sampler, uv + float2(-texel.x, texel.y), 0.0).rgb;
   return color / 16.0;
}

// Mixes bloom into the scene. Every level of the bloom chain is the scene blurred, which moves
// light around but neither adds nor removes any, and the bloom image averages them, so it holds
// as much light as the scene. Interpolating between the two then keeps the image's total light
// the same, however strong the bloom: a little of every pixel's light is spread around it, as a
// lens scatters it.
//
// There is no brightness threshold, as older bloom effects had (only pixels above some value
// glow). A threshold removes light rather than redistributing it, makes the result depend on the
// exposure (a pixel crosses it as the camera adapts, and pops), and is a hard edge in an
// otherwise smooth image. Without one, everything blooms by the same fraction, and it is only
// visible around light much brighter than its surroundings, as in a real camera. Emissive
// surfaces need no special case: their light is in the image at its true, exposed brightness.
float3 BloomMix(float3 scene, float2 uv) {
   if (g_Constants.bloomStrength <= 0.0) {
      return scene;
   }
   const float3 bloom = SampleBloom(uv) * g_Constants.bloomScale;
   return lerp(scene, bloom, g_Constants.bloomStrength);
}

// Maps exposed scene values, which can be far above 1, into the 0-1 range the display can
// show.
//
// This is Khronos' PBR Neutral tone mapper (https://github.com/KhronosGroup/ToneMapping),
// designed for viewing glTF products: colors below about 0.8 pass through almost
// unchanged, so a material's base color looks like its base color, and only highlights are
// compressed, desaturating towards white as they approach it. Filmic curves such as ACES
// instead shift hues and add contrast across the whole range, which suits games with a
// graded look but misrepresents materials.
float3 ToneMapPbrNeutral(float3 color) {
   const float startCompression = 0.8 - 0.04;
   const float desaturation = 0.15;

   // A small toe: very dark values are lowered a little, to keep blacks black after the
   // offset below.
   const float x = min(color.r, min(color.g, color.b));
   const float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
   color -= offset;

   const float peak = max(color.r, max(color.g, color.b));
   if (peak < startCompression) {
      return color;
   }

   // Compress the brightest channel smoothly towards 1, and scale the others with it, so
   // the hue stays the same.
   const float d = 1.0 - startCompression;
   const float newPeak = 1.0 - d * d / (peak + d - startCompression);
   color *= newPeak / peak;

   // The more a color was compressed, the more it moves towards white, as very bright
   // light does on film and in the eye.
   const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
   return lerp(color, float3(newPeak), g);
}

[shader("vertex")]
float4 VertexMain(uint vertexId : SV_VertexID) : SV_Position {
   // Vertices 0, 1, 2 at clip positions (-1, -1), (3, -1) and (-1, 3): one triangle that
   // covers the whole screen (see Skybox.slang).
   const float2 position = float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0;
   return float4(position, 0.0, 1.0);
}

[shader("fragment")]
float4 FragmentMain(float4 position : SV_Position) : SV_Target {
   // SV_Position holds the pixel's centre, such as (10.5, 3.5); truncating gives its texel.
   const float2 uv = position.xy / g_Constants.targetSize;
   if (g_Constants.isAmbientOcclusionViewEnabled != 0) {
      // Squared, roughly undoing the target's sRGB encoding (a gamma of about 2.2), so that the
      // grey shown is the AO's value as it is: 0.5 shows as middle grey on screen.
      uint width, height;
      g_AmbientOcclusion.GetDimensions(width, height);
      const float ao = g_AmbientOcclusion.Load(int3(int2(uv * float2(width, height)), 0));
      return float4(float3(ao * ao), 1.0);
   }
   const float3 scene = g_Constants.isScaled != 0 ? SampleSceneScaled(uv) : g_Scene.Load(int3(int2(position.xy), 0)).rgb;
   const float3 color = BloomMix(scene, uv);
   // Opaque: whatever shows the result (a window, an editor's image) should not see the
   // scene's alpha, which blended surfaces leave meaningless.
   return float4(ToneMapPbrNeutral(color), 1.0);
}
