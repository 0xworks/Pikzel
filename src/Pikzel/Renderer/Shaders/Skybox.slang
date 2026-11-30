// Draws the environment behind everything else: an environment cube (a panorama, or the gradient
// sky), or the atmosphere (FragmentMain and AtmosphereFragmentMain).
//
// A single triangle covers the whole screen. Each pixel turns its screen position back into
// a view direction, by running it backwards through the projection and the camera's
// rotation, then into the environment's own space (its entity may turn it), and looks the
// environment up in that direction. The camera's position is left out, so the environment
// stays infinitely far away however the camera moves.
//
// The triangle is drawn at the far plane (depth 0 in the engine's reversed-Z convention)
// after the opaque geometry, with a depth test that only passes where nothing has been
// drawn: the depth buffer is cleared to 0, and the test is "greater or equal".
//
// The register spaces must match the skybox pipeline in SceneRenderer.cpp:
//
//   space0  push constants  (b0)            the inverse view-projection, the scale and the sun
//   space1  descriptor set  (t0-t2, s0)     the environment cube, the atmosphere's sky-view and
//                                           transmittance tables, and their sampler
//
// Both entry points share the one layout, so one descriptor set serves both; each reads only its
// own textures.

import Atmosphere;
import Pbr;

struct SkyboxConstants {
   // The inverse of (camera rotation x projection), then world to environment: from clip
   // space to a direction in the environment's own space. For the atmosphere, which is not
   // turned, the direction is in world space.
   float4x4 inverseViewProjection;
   // AtmosphereFragmentMain only: the unit direction towards the sun, in world space.
   float3 sunDirection;
   // The environment's intensity times the exposure (see Model.slang): from the cube's
   // values to exposed values in the HDR target (see ToneMap.slang). For the atmosphere, whose
   // tables are in cd/m^2, the exposure alone.
   float scale;
   // AtmosphereFragmentMain only: the sun's illuminance above the atmosphere, lux in each
   // channel.
   float3 sunIlluminance;
};

[[vk::push_constant]] ConstantBuffer<SkyboxConstants> g_Constants : register(b0, space0);
TextureCube g_Environment : register(t0, space1);
Texture2D g_SkyViewLut : register(t1, space1);
Texture2D g_TransmittanceLut : register(t2, space1);
SamplerState g_Sampler : register(s0, space1);

// The brightest exposed value the skybox writes. The sun's disc is about 1.5 billion cd/m^2,
// which overflows half floats (up to 65504) at all but the brightest exposures, and an infinity
// would spread through bloom's sums. Half the range leaves room for those sums.
static const float MAX_EXPOSED_VALUE = 32768.0;

struct VertexOutput {
   float4 position : SV_Position;
   float2 clipPosition : TEXCOORD0;
};

[shader("vertex")]
VertexOutput VertexMain(uint vertexId : SV_VertexID) {
   // Vertices 0, 1, 2 at clip positions (-1, -1), (3, -1) and (-1, 3): one triangle that
   // covers the whole screen, with the parts outside it clipped away. Cheaper than two
   // triangles, which shade the pixels along their shared edge twice.
   const float2 position = float2((vertexId << 1) & 2, vertexId & 2) * 2.0 - 1.0;
   VertexOutput output;
   output.position = float4(position, 0.0, 1.0);
   output.clipPosition = position;
   return output;
}

[shader("fragment")]
float4 FragmentMain(VertexOutput input) : SV_Target {
   // Any point along the pixel's ray will do. Depth 1 (the near plane, in reversed-Z) is
   // always a finite point, unlike the far plane at infinity.
   const float4 point = mul(float4(input.clipPosition, 1.0, 1.0), g_Constants.inverseViewProjection);
   const float3 direction = point.xyz / point.w;
   const float3 radiance = g_Environment.SampleLevel(g_Sampler, direction, 0.0).rgb;
   return float4(radiance * g_Constants.scale, 1.0);
}

// The atmosphere: the sky-view table in the pixel's direction (see Atmosphere.slang), and the
// sun's disc.
[shader("fragment")]
float4 AtmosphereFragmentMain(VertexOutput input) : SV_Target {
   const float4 point = mul(float4(input.clipPosition, 1.0, 1.0), g_Constants.inverseViewProjection);
   const float3 direction = normalize(point.xyz / point.w);
   const float3 sunDirection = g_Constants.sunDirection;

   float width, height;
   g_SkyViewLut.GetDimensions(width, height);
   bool isGroundHit;
   const float2 uv = SkyViewLutUvForDirection(direction, sunDirection, float2(width, height), isGroundHit);
   float3 luminance = g_SkyViewLut.SampleLevel(g_Sampler, uv, 0.0).rgb;

   // The sun's disc, a uniformly bright disc of the sun's angular size (real suns darken towards
   // their edge), which delivers the sun's illuminance: its luminance is the illuminance over the
   // solid angle it covers. Seen through the atmosphere, it is dimmed and reddened by the
   // transmittance along the view ray. Its edge is antialiased over a pixel's width of the angle,
   // from the screen-space derivative (which must be taken outside any branch).
   const float cosAngle = dot(direction, sunDirection);
   const float cosRadius = cos(SUN_ANGULAR_RADIUS);
   const float coverage = saturate((cosAngle - cosRadius) / max(fwidth(cosAngle), 1e-7) + 0.5);
   if (coverage > 0.0 && !isGroundHit) {
      const float solidAngle = 2.0 * PI * (1.0 - cosRadius);
      const float3 transmittance = SampleTransmittance(g_TransmittanceLut, g_Sampler, PLANET_RADIUS + VIEWER_ALTITUDE, direction.y);
      luminance += coverage * g_Constants.sunIlluminance / solidAngle * transmittance;
   }
   return float4(min(luminance * g_Constants.scale, MAX_EXPOSED_VALUE), 1.0);
}
