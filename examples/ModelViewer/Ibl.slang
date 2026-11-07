// Image-based lighting precomputation: compute shaders that turn an environment into the
// textures the shading in Pbr.slang reads. Environment.cpp runs them once, at load time.
// See docs/Lighting.md, "Image-based lighting", for the reasoning behind each step.
//
//   EquirectangularToCube   an HDR panorama  ->  environment cube, mip 0
//   HemisphereToCube        sky and ground colors  ->  environment cube, mip 0
//   DownsampleCube          environment cube mip N - 1  ->  mip N
//   PrefilterSpecular       environment cube  ->  specular cube, one mip per roughness
//   ConvolveIrradiance      environment cube  ->  irradiance cube
//   IntegrateBrdf           nothing  ->  the split-sum BRDF lookup table
//
// Every entry point uses only some of the resources below. Each one's pipeline layout (in
// Environment.cpp) lists just those, at these registers.

import Pbr;

// Must match IblConstants in Environment.cpp.
struct IblConstants {
   float3 skyLuminance;
   // PrefilterSpecular: the perceptual roughness this mip level is filtered for.
   float roughness;
   float3 groundLuminance;
   // PrefilterSpecular and ConvolveIrradiance: how many directions to sample per texel.
   uint sampleCount;
};

[[vk::push_constant]] ConstantBuffer<IblConstants> g_Constants : register(b0, space0);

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

// The direction through the centre of texel (x, y) of a cube face. Faces are in the order
// +X, -X, +Y, -Y, +Z, -Z, and each face's texture u runs right and v down as seen from the
// centre of the cube, which is how the GPU picks a texel when a cube is sampled by
// direction. The mapping is the same in D3D12 and Vulkan.
float3 CubeTexelDirection(uint3 texel, uint size) {
   const float2 uv = (float2(texel.xy) + 0.5) / float(size) * 2.0 - 1.0;
   float3 direction;
   switch (texel.z) {
      case 0: direction = float3(1.0, -uv.y, -uv.x); break;
      case 1: direction = float3(-1.0, -uv.y, uv.x); break;
      case 2: direction = float3(uv.x, 1.0, uv.y); break;
      case 3: direction = float3(uv.x, -1.0, -uv.y); break;
      case 4: direction = float3(uv.x, -uv.y, 1.0); break;
      default: direction = float3(-uv.x, -uv.y, -1.0); break;
   }
   return normalize(direction);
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
// Samples are taken in proportion to cos(theta) (cosine-weighted importance sampling), so
// the estimate of (1 / pi) * integral of L cos is simply the average of the samples.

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

   const float3 n = CubeTexelDirection(id, width);
   float3 tangent, bitangent;
   BuildFrame(n, tangent, bitangent);

   float3 sum = 0.0;
   for (uint i = 0; i < g_Constants.sampleCount; ++i) {
      const float2 xi = Hammersley(i, g_Constants.sampleCount);
      // A uniform point on a disc, projected up onto the hemisphere, is cosine distributed
      // (Malley's method).
      const float radius = sqrt(xi.y);
      const float phi = 2.0 * PI * xi.x;
      const float cosTheta = sqrt(1.0 - xi.y);
      const float3 l = tangent * (radius * cos(phi)) + bitangent * (radius * sin(phi)) + n * cosTheta;
      const float pdf = cosTheta / PI;
      const float level = SampleMipLevel(pdf, g_Constants.sampleCount, float(environmentSize));
      sum += g_SourceCube.SampleLevel(g_Sampler, l, level).rgb;
   }
   g_OutputCube[id] = float4(sum / float(g_Constants.sampleCount), 1.0);
}

// ------------------------------------------------------------------------------------
// The BRDF lookup table
// ------------------------------------------------------------------------------------
//
// The second half of the split sum: the integral of the specular BRDF times cos(theta)
// over the hemisphere, for a white environment. Fresnel makes it depend on F0, but
// Schlick's form, F0 + (1 - F0) Fc with Fc = (1 - V.H)^5, splits it into
//
//    F0 * A + B,   A = integral of f (1 - Fc) / F cos,   B = integral of f Fc / F cos
//
// where A and B depend only on N.V and roughness. They are stored in a 2D table, N.V
// across, roughness down, in red and green.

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
   }
   g_OutputTexture[id.xy] = float4(a / float(sampleCount), b / float(sampleCount), 0.0, 1.0);
}
