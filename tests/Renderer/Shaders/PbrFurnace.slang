// The white furnace test for the OpenPBR shading in Pbr.slang (see PbrFurnaceTests.cpp).
//
// A surface inside a furnace, an environment that is uniformly white in every direction,
// reflects towards the eye exactly its directional albedo: the integral of f cos over the
// hemisphere. A material that absorbs nothing (white, with every layer white) must therefore
// reflect exactly 1, and no material may reflect more than 1. That checks the energy balance
// of each lobe and of the layering at once.
//
// Each thread group integrates one test case, a material seen from one direction, by Monte
// Carlo integration of EvaluateReflectance, the same function punctual lights use, and also
// runs ShadeEnvironment, the environment lighting, in a white environment. The first says
// whether the model conserves energy; comparing the two says whether the split-sum tables and
// layering approximations that environment lighting relies on agree with the lobes they stand
// in for.
//
// A transmissive material reflects part of the light and lets the rest through, so for it the
// test adds EvaluateTransmissionWeight, the light it lets through from behind, which in the
// furnace is also white: reflection and transmission together must make 1.
//
// The integral uses multiple importance sampling (Veach 1997): each sample is drawn from one
// of three distributions, cosine-weighted (for the diffuse and fuzz lobes) and the GGX
// distributions of the base and the coat, and weighted by the balance heuristic, so that
// whichever lobe dominates a direction, some distribution covers it well.

import Pbr;

// Must match the output texture's width in PbrFurnaceTests.cpp.
static const uint CASE_COUNT = 54;
static const uint THREAD_COUNT = 256;
static const uint SAMPLES_PER_THREAD = 4096;

// The white environment, as EnvironmentMaps makes it with a white sky and ground.
TextureCube g_IrradianceMap : register(t0);
TextureCube g_SpecularMap : register(t1);
Texture2D g_BrdfLookupTable : register(t2);
SamplerState g_Sampler : register(s0);
// One column per case: row 0 the integral of f cos, row 1 ShadeEnvironment, each plus the
// transmission weight. Row 2's first ABSORPTION_CASE_COUNT columns hold the Beer-Lambert checks.
RWTexture2D<float4> g_Output : register(u0);

groupshared float3 s_Sums[THREAD_COUNT];

// A white dielectric: specular_weight 1, specular_ior 1.5, white diffuse.
Surface MakeDielectric(float roughness, float diffuseRoughness) {
   Surface surface = (Surface)0;
   surface.baseWeight = 1.0;
   surface.baseColor = 1.0;
   surface.baseDiffuseRoughness = diffuseRoughness;
   surface.specularWeight = 1.0;
   surface.specularColor = 1.0;
   surface.specularRoughness = roughness;
   surface.specularIor = 1.5;
   surface.normal = float3(0.0, 0.0, 1.0);
   surface.tangent = float3(1.0, 0.0, 0.0);
   surface.bitangent = float3(0.0, 1.0, 0.0);
   surface.coatNormal = surface.normal;
   return surface;
}

Surface MakeMetal(float roughness) {
   Surface surface = MakeDielectric(roughness, 0.0);
   surface.baseMetalness = 1.0;
   return surface;
}

void AddCoat(inout Surface surface, float weight, float roughness) {
   surface.features |= MATERIAL_FEATURE_COAT;
   surface.coatWeight = weight;
   surface.coatColor = 1.0;
   surface.coatRoughness = roughness;
   surface.coatIor = 1.6;
   surface.coatDarkening = 1.0;
}

void AddFuzz(inout Surface surface, float roughness) {
   surface.features |= MATERIAL_FEATURE_FUZZ;
   surface.fuzzWeight = 1.0;
   surface.fuzzColor = 1.0;
   surface.fuzzRoughness = roughness;
}

void AddTransmission(inout Surface surface, float weight) {
   surface.features |= MATERIAL_FEATURE_TRANSMISSION;
   surface.transmissionWeight = weight;
   surface.transmissionColor = 1.0;
}

void AddThinFilm(inout Surface surface, float thickness) {
   surface.features |= MATERIAL_FEATURE_THIN_FILM;
   surface.thinFilmWeight = 1.0;
   surface.thinFilmThickness = thickness;
   surface.thinFilmIor = 1.4;
}

// The materials, in the order PbrFurnaceTests.cpp lists them. All but the last are white.
Surface MakeMaterial(uint index) {
   switch (index) {
   case 0:
      return MakeDielectric(0.5, 0.0);
   case 1:
      return MakeDielectric(0.2, 1.0);
   case 2:
      return MakeMetal(0.6);
   case 3:
      return MakeMetal(1.0);
   case 4: {
      Surface surface = MakeDielectric(0.5, 0.0);
      AddCoat(surface, 1.0, 0.2);
      return surface;
   }
   case 5: {
      Surface surface = MakeMetal(0.3);
      AddCoat(surface, 0.5, 0.6);
      return surface;
   }
   case 6: {
      Surface surface = MakeDielectric(0.5, 0.0);
      AddFuzz(surface, 0.5);
      return surface;
   }
   case 7: {
      Surface surface = MakeMetal(0.4);
      AddCoat(surface, 1.0, 0.3);
      AddFuzz(surface, 0.2);
      return surface;
   }
   case 8: {
      Surface surface = MakeMetal(0.5);
      surface.features |= MATERIAL_FEATURE_ANISOTROPY;
      surface.specularRoughnessAnisotropy = 0.8;
      return surface;
   }
   case 9: {
      Surface surface = MakeDielectric(0.4, 0.0);
      AddThinFilm(surface, 0.4);
      return surface;
   }
   case 10: {
      Surface surface = MakeMetal(0.4);
      AddThinFilm(surface, 0.4);
      return surface;
   }
   case 11: {
      Surface surface = MakeDielectric(0.5, 0.0);
      AddTransmission(surface, 1.0);
      return surface;
   }
   case 12: {
      Surface surface = MakeDielectric(0.05, 0.0);
      surface.specularIor = 1.33;
      AddTransmission(surface, 1.0);
      return surface;
   }
   case 13: {
      Surface surface = MakeDielectric(0.9, 0.0);
      surface.specularIor = 2.4;
      AddTransmission(surface, 1.0);
      return surface;
   }
   case 14: {
      Surface surface = MakeDielectric(0.3, 0.5);
      AddTransmission(surface, 0.5);
      return surface;
   }
   case 15: {
      Surface surface = MakeDielectric(0.2, 0.0);
      AddTransmission(surface, 1.0);
      AddCoat(surface, 1.0, 0.3);
      return surface;
   }
   case 16: {
      Surface surface = MakeDielectric(0.4, 0.0);
      AddTransmission(surface, 1.0);
      AddCoat(surface, 0.5, 0.1);
      AddFuzz(surface, 0.5);
      return surface;
   }
   default: {
      // Colored: absorbs, and so must reflect less than 1.
      Surface surface = MakeDielectric(0.4, 0.5);
      surface.baseColor = float3(0.2, 0.4, 0.6);
      AddCoat(surface, 1.0, 0.25);
      surface.coatColor = float3(0.5, 0.7, 0.9);
      AddFuzz(surface, 0.4);
      surface.fuzzColor = float3(0.8, 0.3, 0.3);
      return surface;
   }
   }
}

// The Beer-Lambert checks, for a color of (0.25, 0.5, 0.8) at a depth of 0.1 m: at distance 0,
// at the depth, at twice the depth, and with no depth (a tint). Must match PbrFurnaceTests.cpp.
static const uint ABSORPTION_CASE_COUNT = 4;

float3 EvaluateAbsorptionCase(uint index) {
   const float3 color = float3(0.25, 0.5, 0.8);
   switch (index) {
   case 0:
      return EvaluateTransmissionAbsorption(color, 0.1, 0.0);
   case 1:
      return EvaluateTransmissionAbsorption(color, 0.1, 0.1);
   case 2:
      return EvaluateTransmissionAbsorption(color, 0.1, 0.2);
   default:
      return EvaluateTransmissionAbsorption(color, 0.0, 0.3);
   }
}

// The cosine of the view to the normal for each of the three views of every material.
float GetViewCosine(uint index) {
   const float cosines[3] = {0.95, 0.6, 0.25};
   return cosines[index];
}

// PCG hash (Jarzynski and Olano 2020), for decorrelating each thread's samples.
uint Hash(uint value) {
   const uint state = value * 747796405u + 2891336453u;
   const uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
   return (word >> 22u) ^ word;
}

float2 Random2(inout uint state) {
   state = Hash(state);
   const float x = float(state) / 4294967296.0;
   state = Hash(state);
   const float y = float(state) / 4294967296.0;
   return float2(x, y);
}

// A direction around +z, with density cos(theta) / pi.
float3 SampleCosine(float2 xi) {
   const float phi = 2.0 * PI * xi.x;
   const float r = sqrt(xi.y);
   return float3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - xi.y, 0.0)));
}

// A half vector around +z with density D(h) (n.h), for GGX with alpha.x along x (the tangent)
// and alpha.y along y, reflected about to give l, with density D(h) (n.h) / (4 v.h).
//
// GGX is a stretched copy of itself: its microfacet slopes are those of GGX with alpha 1,
// scaled by alpha along each axis. So a slope is drawn for alpha 1, whose slope magnitude
// follows tan^2(theta) = u / (1 - u), and stretched.
float3 SampleGgx(float2 xi, float2 alpha, float3 v) {
   const float phi = 2.0 * PI * xi.x;
   const float slopeLength = sqrt(xi.y / max(1.0 - xi.y, 1e-7));
   const float2 slope = alpha * slopeLength * float2(cos(phi), sin(phi));
   const float3 h = normalize(float3(-slope, 1.0));
   return reflect(-v, h);
}

float GgxPdf(float3 l, float3 v, float2 alpha) {
   const float3 h = normalize(l + v);
   const float vDotH = dot(v, h);
   if (l.z <= 0.0 || vDotH <= 0.0) {
      return 0.0;
   }
   return DistributionGgxAnisotropic(h.z, h.x, h.y, alpha) * h.z / (4.0 * vDotH);
}

[shader("compute")]
[numthreads(THREAD_COUNT, 1, 1)]
void IntegrateFurnace(uint3 groupId : SV_GroupID, uint threadIndex : SV_GroupIndex) {
   const uint caseIndex = groupId.x;
   const Surface surface = MakeMaterial(caseIndex / 3);
   const float nDotV = GetViewCosine(caseIndex % 3);
   const float3 v = float3(sqrt(1.0 - nDotV * nDotV), 0.0, nDotV);

   EnvironmentMaps environment;
   environment.irradiance = g_IrradianceMap;
   environment.specular = g_SpecularMap;
   environment.specularMipCount = 6;
   environment.brdfLookupTable = g_BrdfLookupTable;
   environment.linearSampler = g_Sampler;
   environment.worldToEnvironment = float3x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0);
   environment.intensity = 1.0;

   const SurfaceView view = PrepareSurfaceView(surface, v, LookUpBaseAlbedo(surface, v, environment), LookUpCoatAlbedo(surface, v, environment));

   // The sampling distributions' alphas, along the tangent (x) and bitangent (y).
   const float2 baseAlpha = HasFeature(surface, MATERIAL_FEATURE_ANISOTROPY) ? GetAnisotropicAlpha(surface) : float2(GetAlpha(surface));
   const float2 coatAlpha = HasFeature(surface, MATERIAL_FEATURE_COAT) ? float2(RoughnessToAlpha(surface.coatRoughness)) : baseAlpha;

   uint state = Hash(caseIndex * THREAD_COUNT + threadIndex + 1u);
   float3 sum = 0.0;
   for (uint i = 0; i < SAMPLES_PER_THREAD; ++i) {
      const float2 xi = Random2(state);
      const uint strategy = i % 3;
      float3 l;
      if (strategy == 0) {
         l = SampleCosine(xi);
      } else if (strategy == 1) {
         l = SampleGgx(xi, baseAlpha, v);
      } else {
         l = SampleGgx(xi, coatAlpha, v);
      }
      if (l.z <= 0.0) {
         continue;
      }
      // The balance heuristic for one sample from an equal mix of the three: the estimate is
      // f cos over the mix's density.
      const float pdf = (l.z / PI + GgxPdf(l, v, baseAlpha) + GgxPdf(l, v, coatAlpha)) / 3.0;
      if (pdf > 0.0) {
         sum += EvaluateReflectance(surface, view, l) / pdf;
      }
   }
   s_Sums[threadIndex] = sum / float(SAMPLES_PER_THREAD);

   // Sum the threads' estimates by halving: each step adds the upper half into the lower.
   for (uint stride = THREAD_COUNT / 2; stride > 0; stride /= 2) {
      GroupMemoryBarrierWithGroupSync();
      if (threadIndex < stride) {
         s_Sums[threadIndex] += s_Sums[threadIndex + stride];
      }
   }
   if (threadIndex == 0) {
      // The furnace's light arriving from behind is white too, so the transmitted light is the
      // weight itself.
      const float3 transmission = EvaluateTransmissionWeight(surface, view);
      g_Output[uint2(caseIndex, 0)] = float4(s_Sums[0] / float(THREAD_COUNT) + transmission, 1.0);
      g_Output[uint2(caseIndex, 1)] = float4(ShadeEnvironment(surface, view, environment, float3(1.0), 1.0) + transmission, 1.0);
   }
   if (caseIndex == 0 && threadIndex < ABSORPTION_CASE_COUNT) {
      g_Output[uint2(threadIndex, 2)] = float4(EvaluateAbsorptionCase(threadIndex), 1.0);
   }
}
