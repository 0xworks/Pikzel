// Draws the environment behind everything else.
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
//   space0  push constants  (b0)        the inverse view-projection and the scale
//   space1  descriptor set  (t0, s0)    the environment cube and its sampler

import Pbr;

struct SkyboxConstants {
   // The inverse of (camera rotation x projection), then world to environment: from clip
   // space to a direction in the environment's own space.
   float4x4 inverseViewProjection;
   // The environment's intensity times the exposure (see Model.slang): from the cube's
   // values to display values, before tone mapping.
   float scale;
};

[[vk::push_constant]] ConstantBuffer<SkyboxConstants> g_Constants : register(b0, space0);
TextureCube g_Environment : register(t0, space1);
SamplerState g_Sampler : register(s0, space1);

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
   return float4(ToneMapPbrNeutral(radiance * g_Constants.scale), 1.0);
}
