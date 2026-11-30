// Image-based lighting precomputation: compute shaders that turn an environment into the
// textures the shading in Pbr.slang reads. Environment.cpp runs them once, at load time.
// See docs/Lighting.md, "Image-based lighting", for the reasoning behind each step.
//
//   EquirectangularToCube   an HDR panorama  ->  environment cube, mip 0
//   HemisphereToCube        sky and ground colors  ->  environment cube, mip 0
//   AtmosphereToCube        the atmosphere's sky-view table  ->  environment cube, mip 0
//   DownsampleCube          environment cube mip N - 1  ->  mip N
//   PrefilterSpecular       environment cube  ->  specular cube, one mip per roughness
//   ConvolveIrradiance      environment cube  ->  irradiance cube
//   IntegrateBrdf           nothing  ->  the split-sum BRDF lookup table
//
// Every entry point uses only some of the resources below. Each one's pipeline layout (in
// EnvironmentMaps.cpp) lists just those, at these registers.

import Atmosphere;
import Pbr;

// Must match IblConstants in EnvironmentMaps.cpp.
struct IblConstants {
   float3 skyLuminance;
   // PrefilterSpecular: the perceptual roughness this mip level is filtered for.
   float roughness;
   float3 groundLuminance;
   // PrefilterSpecular: how many directions to sample per texel.
   uint sampleCount;
   // AtmosphereToCube: the unit direction towards the sun, in world space.
   float3 sunDirection;
   float padding;
};

[[vk::push_constant]] ConstantBuffer<IblConstants> g_Constants : register(b0, space0);

// A panorama (EquirectangularToCube) or the atmosphere's sky-view table (AtmosphereToCube).
Texture2D g_Equirectangular : register(t0, space1);
TextureCube g_SourceCube : register(t1, space1);
SamplerState g_Sampler : register(s0, space1);
// The format attribute tells Vulkan what is stored; D3D12 takes it from the view.
[format("rgba16f")] RWTexture2DArray<float4> g_OutputCube : register(u0, space1);
[format("rgba16f")] RWTexture2D<float4> g_OutputTexture : register(u1, space1);

// The largest value a 16-bit float holds. The core of the sun in an HDR panorama can be
// brighter still; clamping keeps it finite rather than turning it into infinity.
static const float MAX_HALF = 65504.0;

// ------------------------------------------------------------------------------------
// Directions
// ------------------------------------------------------------------------------------

// The point on the cube [-1, 1]^3 through the centre of texel (x, y) of a cube face, not
// normalised. Faces are in the order +X, -X, +Y, -Y, +Z, -Z, and each face's texture u runs
// right and v down as seen from the centre of the cube, which is how the GPU picks a texel
// when a cube is sampled by direction. The mapping is the same in D3D12 and Vulkan.
float3 CubeTexelPoint(uint3 texel, uint size) {
   const float2 uv = (float2(texel.xy) + 0.5) / float(size) * 2.0 - 1.0;
   switch (texel.z) {
      case 0: return float3(1.0, -uv.y, -uv.x);
      case 1: return float3(-1.0, -uv.y, uv.x);
      case 2: return float3(uv.x, 1.0, uv.y);
      case 3: return float3(uv.x, -1.0, -uv.y);
      case 4: return float3(uv.x, -uv.y, 1.0);
      default: return float3(-uv.x, -uv.y, -1.0);
   }
}

// The direction through the centre of texel (x, y) of a cube face.
float3 CubeTexelDirection(uint3 texel, uint size) {
   return normalize(CubeTexelPoint(texel, size));
}

// The solid angle a cube texel covers, given the point through its centre. A texel of side
// 2 / size on the face plane at distance 1 is seen at distance |p|, and tilted by the angle
// whose cosine is 1 / |p|, so it covers (2 / size)^2 / |p|^3 steradians. Texels near a face's
// corners cover about a fifth of those at its centre.
float CubeTexelSolidAngle(float3 p, uint size) {
   const float side = 2.0 / float(size);
   const float lengthSquared = dot(p, p);
   return side * side / (lengthSquared * sqrt(lengthSquared));
}

// An orthonormal frame around n, for turning samples generated around +Z into samples
// around n.
void BuildFrame(float3 n, out float3 tangent, out float3 bitangent) {
   const float3 up = abs(n.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
   tangent = normalize(cross(up, n));
   bitangent = cross(n, tangent);
}

// The i-th of n points of the Hammersley set: well spread over the unit square, with no
// clumps or gaps, so a few hundred samples integrate as well as many more random ones.
// The second coordinate is i with its bits reversed, read as a fraction.
float2 Hammersley(uint i, uint n) {
   return float2(float(i) / float(n), float(reversebits(i)) * 2.3283064365386963e-10);
}

// ------------------------------------------------------------------------------------
// Building the environment cube
// ------------------------------------------------------------------------------------

// HDR panoramas are usually equirectangular: longitude across the image, latitude down
// it, like a map of the world. The middle of the image is straight ahead (-Z, the way an
// unrotated camera looks), its top is straight up, and right in the image is to the right
// (+X), so the panorama is not mirrored.
float2 DirectionToEquirectangular(float3 d) {
   const float u = 0.5 + atan2(d.x, -d.z) / (2.0 * PI);
   const float v = acos(clamp(d.y, -1.0, 1.0)) / PI;
   return float2(u, v);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void EquirectangularToCube(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float3 direction = CubeTexelDirection(id, width);
   const float3 radiance = g_Equirectangular.SampleLevel(g_Sampler, DirectionToEquirectangular(direction), 0.0).rgb;
   g_OutputCube[id] = float4(min(radiance, MAX_HALF), 1.0);
}

// The fallback environment when there is no HDR image: the sky above the horizon blending
// into the ground below it.
[shader("compute")]
[numthreads(8, 8, 1)]
void HemisphereToCube(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float3 direction = CubeTexelDirection(id, width);
   const float3 radiance = lerp(g_Constants.groundLuminance, g_Constants.skyLuminance, smoothstep(-0.2, 0.2, direction.y));
   g_OutputCube[id] = float4(radiance, 1.0);
}

// The atmosphere's sky, read from its sky-view table in each texel's direction, as the skybox
// reads it, but without the sun's disc (see EnvironmentMaps). The cube is in world space.
[shader("compute")]
[numthreads(8, 8, 1)]
void AtmosphereToCube(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float3 direction = CubeTexelDirection(id, width);
   uint tableWidth, tableHeight;
   g_Equirectangular.GetDimensions(tableWidth, tableHeight);
   bool isGroundHit;
   const float2 uv = SkyViewLutUvForDirection(direction, g_Constants.sunDirection, float2(tableWidth, tableHeight), isGroundHit);
   const float3 luminance = g_Equirectangular.SampleLevel(g_Sampler, uv, 0.0).rgb;
   g_OutputCube[id] = float4(min(luminance, MAX_HALF), 1.0);
}

// Each texel of mip N is the average of the 2x2 texels of mip N - 1 it covers. Sampling
// mip N - 1 bilinearly at the texel's centre, which is the shared corner of those four,
// averages them in one fetch.
[shader("compute")]
[numthreads(8, 8, 1)]
void DownsampleCube(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   g_OutputCube[id] = g_SourceCube.SampleLevel(g_Sampler, CubeTexelDirection(id, width), 0.0);
}

// ------------------------------------------------------------------------------------
// Summing a whole environment level
// ------------------------------------------------------------------------------------
//
// Both the specular and the diffuse precomputation integrate the environment times a lobe
// around a direction. The usual way is to sample: pick directions where the lobe is large
// and average what the environment holds there. Outdoor skies defeat it. A clear sun can
// be ten thousand times brighter than the sky while covering a ten-thousandth of it, so it
// supplies most of the light on the sunny side, yet only a handful of samples land on it.
// How many, and with what filter weights, changes from texel to texel, and the result
// comes out blotchy. More samples only make the blotches smaller (filtered importance
// sampling, below, then reads a sharper level, where the sun is just as hard to hit).
//
// Wide lobes are instead integrated exactly over a small level of the environment: every
// one of its texels is visited and weighted by the lobe and by the solid angle it covers.
// Each level is the box-filtered average of the one above, so it keeps all of the light, a
// small, intensely bright sun included; summing just moves the sun to the centre of its
// texel, a few degrees, which a wide lobe cannot show.

// The size of the level summed: 32x32 per face, 6144 texels per output texel, each about
// 2.8 degrees across.
static const uint SUM_SOURCE_SIZE = 32;

// The mip level of an environment of the given size that is SUM_SOURCE_SIZE across.
// Sampling the direction through a texel's centre there, with bilinear filtering, returns
// exactly that texel.
float SumSourceLevel(uint environmentSize) {
   return log2(float(environmentSize) / float(SUM_SOURCE_SIZE));
}

// ------------------------------------------------------------------------------------
// Specular: prefiltering for the split-sum approximation
// ------------------------------------------------------------------------------------
//
// The light a glossy surface reflects towards the eye is the environment seen through its
// specular lobe: an integral over every incoming direction, too expensive per pixel. The
// split-sum approximation (Karis 2013, "Real Shading in Unreal Engine 4") separates it
// into two parts that can each be precomputed:
//
//    integral of L(l) f(l, v) cos(l) dl
//       ~  [ the environment averaged over the lobe ]  x  [ integral of f cos ]
//
// The first part depends on the direction and roughness only, if the lobe is assumed to
// be seen head on (v = n = r). It is stored in a cube with one mip level per roughness,
// rougher in smaller levels, since a blurrier image needs fewer texels. The second part is
// IntegrateBrdf below. The assumption v = n loses the stretching of reflections at grazing
// angles, the main visible cost of the approximation.

// A half vector h, distributed like GGX's normal distribution D around n. Reflecting the
// view direction about h gives a light direction l where the lobe is large, so samples go
// where they matter (importance sampling).
float3 ImportanceSampleGgx(float2 xi, float alpha, float3 n) {
   const float phi = 2.0 * PI * xi.x;
   // Inverting the cumulative distribution of D turns a uniform number into cos(theta).
   const float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
   const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
   float3 tangent, bitangent;
   BuildFrame(n, tangent, bitangent);
   return normalize(tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) + n * cosTheta);
}

// The mip level of the environment to read a sample from ("filtered importance sampling",
// Colbert and Krivanek 2007). A sample stands for a patch of directions about 1 / (N pdf)
// steradians wide. Reading from the mip level whose texels are that size averages the patch
// instead of picking one point in it, so bright spots such as the sun are spread over
// their neighbourhood instead of showing as scattered dots ("fireflies").
float SampleMipLevel(float pdf, uint sampleCount, float environmentSize) {
   const float sampleSolidAngle = 1.0 / (float(sampleCount) * pdf + 1e-6);
   const float texelSolidAngle = 4.0 * PI / (6.0 * environmentSize * environmentSize);
   // Each mip level has 4 times the solid angle per texel, hence the 0.5 (a square root).
   return max(0.5 * log2(sampleSolidAngle / texelSolidAngle), 0.0);
}

// Which lobes are summed exactly over the SUM_SOURCE_SIZE level, rather than sampled.
//
// Summing is exact only if the source texels are small next to the lobe. A GGX lobe in
// light directions is about 2 alpha radians in radius (twice the spread of h, as l is h's
// reflection), and a source texel is about (pi / 2) / SUM_SOURCE_SIZE = 0.05 radians across,
// so 2 alpha >= 6 texels needs alpha >= 0.15, roughness 0.39 and up. Narrower lobes would
// need a finer level, and the cost grows with its texel count times the output's: the 0.2
// roughness level, 128x128 per face, summed over a 128x128 level, is ten billion fetches.
// Narrow lobes are sampled instead, which works far better for them anyway: their samples
// are packed so closely that many of them land on the sun.
static const float EXACT_SPECULAR_MIN_ALPHA = 0.15;

// The environment averaged over the GGX lobe around n, with the same weights the sampling
// below converges to: D(h) (N.L), where h is the half vector between v = n and l.
float3 PrefilterSpecularExact(float3 n, float alpha, uint environmentSize) {
   const float level = SumSourceLevel(environmentSize);
   float3 sum = 0.0;
   float weight = 0.0;
   for (uint face = 0; face < 6; ++face) {
      for (uint y = 0; y < SUM_SOURCE_SIZE; ++y) {
         for (uint x = 0; x < SUM_SOURCE_SIZE; ++x) {
            const float3 p = CubeTexelPoint(uint3(x, y, face), SUM_SOURCE_SIZE);
            const float3 l = normalize(p);
            const float nDotL = dot(n, l);
            if (nDotL > 0.0) {
               // h = normalize(n + l), so N.H = |n + l| / 2 = sqrt((1 + N.L) / 2).
               const float nDotH = sqrt(0.5 + 0.5 * nDotL);
               const float w = DistributionGgx(nDotH, alpha) * nDotL * CubeTexelSolidAngle(p, SUM_SOURCE_SIZE);
               sum += g_SourceCube.SampleLevel(g_Sampler, l, level).rgb * w;
               weight += w;
            }
         }
      }
   }
   return sum / max(weight, 1e-6);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void PrefilterSpecular(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   uint environmentSize, environmentHeight, environmentMips;
   g_SourceCube.GetDimensions(0, environmentSize, environmentHeight, environmentMips);

   const float3 n = CubeTexelDirection(id, width);
   const float3 v = n;

   // A perfect mirror reflects just one direction. Read it from the environment level
   // closest in size to this one.
   if (g_Constants.roughness <= 0.0) {
      const float level = log2(float(environmentSize) / float(width));
      g_OutputCube[id] = float4(g_SourceCube.SampleLevel(g_Sampler, n, level).rgb, 1.0);
      return;
   }

   // The same minimum roughness as the BRDF, so the two agree.
   const float roughness = max(g_Constants.roughness, 0.045);
   const float alpha = roughness * roughness;
   if (alpha >= EXACT_SPECULAR_MIN_ALPHA) {
      g_OutputCube[id] = float4(PrefilterSpecularExact(n, alpha, environmentSize), 1.0);
      return;
   }

   float3 sum = 0.0;
   float weight = 0.0;
   for (uint i = 0; i < g_Constants.sampleCount; ++i) {
      const float3 h = ImportanceSampleGgx(Hammersley(i, g_Constants.sampleCount), alpha, n);
      const float3 l = reflect(-v, h);
      const float nDotL = dot(n, l);
      if (nDotL <= 0.0) {
         continue;
      }
      // The probability density of l: D(h) (N.H) / (4 V.H), which with v = n is D / 4.
      const float nDotH = saturate(dot(n, h));
      const float pdf = DistributionGgx(nDotH, alpha) / 4.0;
      const float level = SampleMipLevel(pdf, g_Constants.sampleCount, float(environmentSize));
      // Weighting by N.L is an empirical refinement from Karis 2013 that matches reference
      // renders better than the unweighted average.
      sum += g_SourceCube.SampleLevel(g_Sampler, l, level).rgb * nDotL;
      weight += nDotL;
   }
   g_OutputCube[id] = float4(sum / max(weight, 1e-6), 1.0);
}

// ------------------------------------------------------------------------------------
// Diffuse: irradiance
// ------------------------------------------------------------------------------------
//
// A Lambertian surface reflects (albedo / pi) times its irradiance, the light arriving from
// the whole hemisphere around its normal, weighted by cos(theta). That depends only on
// the normal, so it can be stored per direction. It varies smoothly, so a small cube holds
// it. The cube stores irradiance / pi, so that shading only multiplies by albedo.
//
// It is summed exactly over the SUM_SOURCE_SIZE level, as described above: the cosine lobe
// is as wide as lobes come.

[shader("compute")]
[numthreads(8, 8, 1)]
void ConvolveIrradiance(uint3 id : SV_DispatchThreadID) {
   uint width, height, layers;
   g_OutputCube.GetDimensions(width, height, layers);
   if (id.x >= width || id.y >= height) {
      return;
   }
   uint environmentSize, environmentHeight, environmentMips;
   g_SourceCube.GetDimensions(0, environmentSize, environmentHeight, environmentMips);
   const float level = SumSourceLevel(environmentSize);

   const float3 n = CubeTexelDirection(id, width);
   float3 sum = 0.0;
   for (uint face = 0; face < 6; ++face) {
      for (uint y = 0; y < SUM_SOURCE_SIZE; ++y) {
         for (uint x = 0; x < SUM_SOURCE_SIZE; ++x) {
            const float3 p = CubeTexelPoint(uint3(x, y, face), SUM_SOURCE_SIZE);
            const float3 l = normalize(p);
            const float nDotL = dot(n, l);
            if (nDotL > 0.0) {
               sum += g_SourceCube.SampleLevel(g_Sampler, l, level).rgb * (nDotL * CubeTexelSolidAngle(p, SUM_SOURCE_SIZE));
            }
         }
      }
   }
   g_OutputCube[id] = float4(sum / PI, 1.0);
}

// ------------------------------------------------------------------------------------
// The BRDF lookup table
// ------------------------------------------------------------------------------------
//
// The second half of the split sum: the integral of the specular BRDF times cos(theta)
// over the hemisphere, for a white environment. Fresnel makes it depend on F0, but
// Schlick's form, F0 (1 - Fc) + F90 Fc with Fc = (1 - V.H)^5, splits it into
//
//    F0 * A + F90 * B,   A = integral of f (1 - Fc) / F cos,   B = integral of f Fc / F cos
//
// where A and B depend only on N.V and roughness. A metal's F82-tint Fresnel (see
// FresnelF82Tint in Pbr.slang) subtracts a scaled bump, mu (1 - mu)^6 with mu = V.H, from
// Schlick's, so its integral needs a third part:
//
//    C = integral of f mu (1 - mu)^6 / F cos
//
// They are stored in a 2D table, N.V across, roughness down, in red, green and blue.

[shader("compute")]
[numthreads(8, 8, 1)]
void IntegrateBrdf(uint3 id : SV_DispatchThreadID) {
   uint width, height;
   g_OutputTexture.GetDimensions(width, height);
   if (id.x >= width || id.y >= height) {
      return;
   }
   const float nDotV = (float(id.x) + 0.5) / float(width);
   const float roughness = max((float(id.y) + 0.5) / float(height), 0.045);
   const float alpha = roughness * roughness;

   // Any view direction with this N.V will do; the integral is symmetric about n.
   const float3 n = float3(0.0, 0.0, 1.0);
   const float3 v = float3(sqrt(1.0 - nDotV * nDotV), 0.0, nDotV);

   const uint sampleCount = 1024;
   float a = 0.0;
   float b = 0.0;
   float c = 0.0;
   for (uint i = 0; i < sampleCount; ++i) {
      const float3 h = ImportanceSampleGgx(Hammersley(i, sampleCount), alpha, n);
      const float3 l = reflect(-v, h);
      const float nDotL = saturate(l.z);
      if (nDotL <= 0.0) {
         continue;
      }
      const float nDotH = saturate(h.z);
      const float vDotH = saturate(dot(v, h));
      // With samples drawn in proportion to D (N.H) / (4 V.H), each one's contribution
      // f cos / pdf reduces to V * 4 (N.L) (V.H) / (N.H), where V is the visibility term.
      const float visibility = VisibilitySmithGgxCorrelated(nDotV, nDotL, alpha);
      const float g = visibility * 4.0 * nDotL * vDotH / max(nDotH, 1e-6);
      const float fc = pow(1.0 - vDotH, 5.0);
      a += (1.0 - fc) * g;
      b += fc * g;
      c += vDotH * pow(1.0 - vDotH, 6.0) * g;
   }
   g_OutputTexture[id.xy] = float4(a / float(sampleCount), b / float(sampleCount), c / float(sampleCount), 1.0);
}
