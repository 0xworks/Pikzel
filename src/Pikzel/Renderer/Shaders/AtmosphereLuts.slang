// The atmosphere's lookup tables, made by compute shaders (see Atmosphere.slang for the model, and
// "Atmosphere" in docs/Lighting.md). Each entry point writes one texel per thread:
//
//   TransmittanceLut        nothing  ->  transmittance to the top of the atmosphere, by altitude
//                                        and direction
//   MultipleScatteringLut   transmittance  ->  light scattered more than once, by altitude and
//                                              the sun's direction
//   SkyViewLut              transmittance, multiple scattering  ->  the sky seen by the viewer,
//                                                                  by direction
//
// The first two depend only on the atmosphere, so they are made again only when it changes. The
// sky view depends on the sun too, and is made every frame. Each entry point uses only some of the
// resources below; its pipeline layout (in Atmosphere.cpp) lists just those, at these registers.

import Atmosphere;
import Pbr;

// Must match AtmosphereConstants in Atmosphere.cpp.
struct AtmosphereConstants {
   float3 groundAlbedo;
   float airDensity;
   // SkyViewLut only: the sun's illuminance above the atmosphere, lux in each channel.
   float3 sunIlluminance;
   float haze;
   // SkyViewLut only: the cosine of the sun's angle from the viewer's zenith.
   float cosSunZenith;
   float padding0;
   float padding1;
   float padding2;
};

[[vk::push_constant]] ConstantBuffer<AtmosphereConstants> g_Constants : register(b0, space0);

RWTexture2D<float4> g_Output : register(u0, space1);
Texture2D g_TransmittanceLut : register(t0, space1);
Texture2D g_MultipleScatteringLut : register(t1, space1);
SamplerState g_Sampler : register(s0, space1);

// Steps along each ray. Transmittance is smooth and cheap, and each multiple scattering texel
// marches 64 rays, so fewer steps suffice there. Hillaire uses the same counts.
static const uint TRANSMITTANCE_STEP_COUNT = 40;
static const uint MULTIPLE_SCATTERING_STEP_COUNT = 20;
static const uint SKY_VIEW_STEP_COUNT = 30;

// The multiple scattering table marches this many rays per texel in each of two dimensions.
static const uint MULTIPLE_SCATTERING_DIRECTION_ROOT = 8;

// The direction at angle acos(cosZenith) from up, turned azimuthally from the x axis by
// (cosAzimuth, sinAzimuth).
float3 DirectionFromAngles(const float cosZenith, const float cosAzimuth, const float sinAzimuth) {
   const float sinZenith = sqrt(saturate(1.0 - cosZenith * cosZenith));
   return float3(sinZenith * cosAzimuth, cosZenith, sinZenith * sinAzimuth);
}

// The texel this thread writes, as uv, or false if it is beyond the output's edge.
bool GetTexelUv(const uint2 id, out float2 uv, out float2 size) {
   uint width, height;
   g_Output.GetDimensions(width, height);
   size = float2(width, height);
   uv = (float2(id) + 0.5) / size;
   return id.x < width && id.y < height;
}

// The optical depth along a ray up to the top of the atmosphere (the sum of extinction times
// distance), with the same growing steps as IntegrateScattering, and its exponential.
[shader("compute")]
[numthreads(8, 8, 1)]
void TransmittanceLut(uint3 id : SV_DispatchThreadID) {
   float2 uv, size;
   if (!GetTexelUv(id.xy, uv, size)) {
      return;
   }
   float r, mu;
   TransmittanceLutParameters(uv, r, mu);
   const float3 origin = float3(0.0, r, 0.0);
   const float3 direction = DirectionFromAngles(mu, 1.0, 0.0);
   const float rayLength = max(RaySphereNearest(origin, direction, ATMOSPHERE_RADIUS), 0.0);

   float3 opticalDepth = 0.0;
   float previousDistance = 0.0;
   for (uint stepIndex = 0; stepIndex < TRANSMITTANCE_STEP_COUNT; ++stepIndex) {
      const float fraction = float(stepIndex + 1) / float(TRANSMITTANCE_STEP_COUNT);
      const float stepEnd = rayLength * fraction * fraction;
      const float stepLength = stepEnd - previousDistance;
      const float3 position = origin + direction * (previousDistance + 0.5 * stepLength);
      previousDistance = stepEnd;
      opticalDepth += SampleMedium(length(position) - PLANET_RADIUS, g_Constants.airDensity, g_Constants.haze).extinction * stepLength;
   }
   g_Output[id.xy] = float4(exp(-opticalDepth), 1.0);
}

// Hillaire's multiple scattering approximation. Light scattered twice, three times and more makes
// the sky brighter, and is most of what lights it at twilight, but tracing each order of
// scattering is too slow. Two simplifications make it a small table:
//
//  - Light scattered twice or more has been spread around so much that it arrives at a point
//    from all directions nearly equally. So only how much arrives matters, not where from, and
//    every order after the first is scattered with a uniform phase function.
//  - The point's surroundings (the atmosphere within the few kilometres light travels between
//    scattering events) are taken to be like the point itself, so each order of scattering
//    returns the same fraction, f_ms, of the light that arrived to the point as the order
//    before.
//
// Then if L2 is the light arriving at a point after scattering twice, the total over all orders
// is a geometric series, L2 (1 + f_ms + f_ms^2 + ...) = L2 / (1 - f_ms). L2 and f_ms are found by
// marching rays in 64 directions spread evenly over the sphere: L2 is the average sunlight
// scattered once towards the point (with the uniform phase, so it stands for the second
// scattering, at the point), and f_ms the average fraction of uniform light scattered back.
// Both include light reflected by the ground.
//
// The result depends only on the point's altitude and the sun's angle from its zenith (u is the
// cosine of that angle, from -1 to 1), per unit of sun illuminance.
[shader("compute")]
[numthreads(8, 8, 1)]
void MultipleScatteringLut(uint3 id : SV_DispatchThreadID) {
   float2 uv, size;
   if (!GetTexelUv(id.xy, uv, size)) {
      return;
   }
   const float cosSunZenith = TexelRangeToUnit(uv.x, size.x) * 2.0 - 1.0;
   // Kept within the atmosphere, clear of its bounds, where rays would start on them.
   const float altitude = clamp(TexelRangeToUnit(uv.y, size.y) * (ATMOSPHERE_RADIUS - PLANET_RADIUS), VIEWER_ALTITUDE, ATMOSPHERE_RADIUS - PLANET_RADIUS - VIEWER_ALTITUDE);
   const float3 origin = float3(0.0, PLANET_RADIUS + altitude, 0.0);
   const float3 sunDirection = DirectionFromAngles(cosSunZenith, 1.0, 0.0);

   float3 secondOrder = 0.0;
   float3 transfer = 0.0;
   const uint root = MULTIPLE_SCATTERING_DIRECTION_ROOT;
   for (uint i = 0; i < root; ++i) {
      for (uint j = 0; j < root; ++j) {
         // Evenly spaced azimuths and evenly spaced cosines of the zenith angle: equal areas of
         // the sphere.
         const float azimuth = 2.0 * PI * (float(i) + 0.5) / float(root);
         const float cosZenith = 1.0 - 2.0 * (float(j) + 0.5) / float(root);
         const float3 direction = DirectionFromAngles(cosZenith, cos(azimuth), sin(azimuth));
         // The transmittance table stands in for the multiple scattering table, which is not read
         // (see IntegrateScattering).
         const ScatteredLight light = IntegrateScattering(origin, direction, sunDirection, 1.0, g_Constants.airDensity, g_Constants.haze, saturate(g_Constants.groundAlbedo), MULTIPLE_SCATTERING_STEP_COUNT, true, g_TransmittanceLut, g_TransmittanceLut, g_Sampler);
         secondOrder += light.luminance;
         transfer += light.transfer;
      }
   }
   const float directionCount = float(root * root);
   secondOrder /= directionCount;
   transfer /= directionCount;
   g_Output[id.xy] = float4(secondOrder / (1.0 - transfer), 1.0);
}

// The sky from the viewer: single scattering marched along each direction, plus multiple
// scattering from its table, and the ground below the horizon. The sun lies at azimuth 0, along x.
[shader("compute")]
[numthreads(8, 8, 1)]
void SkyViewLut(uint3 id : SV_DispatchThreadID) {
   float2 uv, size;
   if (!GetTexelUv(id.xy, uv, size)) {
      return;
   }
   const float viewHeight = PLANET_RADIUS + VIEWER_ALTITUDE;
   float cosViewZenith, cosAzimuth;
   SkyViewLutParameters(uv, viewHeight, size, cosViewZenith, cosAzimuth);
   const float3 direction = DirectionFromAngles(cosViewZenith, cosAzimuth, sqrt(saturate(1.0 - cosAzimuth * cosAzimuth)));
   const float3 sunDirection = DirectionFromAngles(g_Constants.cosSunZenith, 1.0, 0.0);
   const float3 origin = float3(0.0, viewHeight, 0.0);
   const ScatteredLight light = IntegrateScattering(origin, direction, sunDirection, g_Constants.sunIlluminance, g_Constants.airDensity, g_Constants.haze, saturate(g_Constants.groundAlbedo), SKY_VIEW_STEP_COUNT, false, g_TransmittanceLut, g_MultipleScatteringLut, g_Sampler);
   g_Output[id.xy] = float4(light.luminance, 1.0);
}
